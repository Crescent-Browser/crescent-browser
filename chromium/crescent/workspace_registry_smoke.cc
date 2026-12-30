// Copyright 2026 Crescent Authors. MIT License.
// Synthetic per-Profile Space registry and corruption/atomicity regressions.
#include "crescent/theme_test_support.h"
#include "crescent/workspace_selection.h"
#include "crescent/archive_policy.h"
#include "crescent/workspace_prefs.h"
#include "crescent/folder_preview_policy.h"
#include "crescent/space_move_row.h"
#include "crescent/space_operations.h"
#include "crescent/space_row_order_policy.h"
#include "crescent/themes.h"
#include "base/command_line.h"
#include "base/task/single_thread_task_executor.h"
#include "components/prefs/in_memory_pref_store.h"
#include "components/prefs/pref_service_factory.h"
#include "base/at_exit.h"
#include "base/check.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/uuid.h"
#include <iostream>
#include <utility>
#include <vector>
int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  crescent::LoadShippedThemesForTesting();  // the names, shades and defaults the browser reads at startup
  const auto now = base::Time::Now();
  const auto expired = now - base::Hours(12);
  CHECK(crescent::ShouldAutoArchive(12, expired, now, false, false, false, false, false, true));
  CHECK(!crescent::ShouldAutoArchive(12, expired + base::Seconds(1), now, false, false, false, false, false, true));
  CHECK(!crescent::ShouldAutoArchive(0, expired, now, false, false, false, false, false, true));
  CHECK(!crescent::ShouldAutoArchive(-1, expired, now, false, false, false, false, false, true));
  CHECK(!crescent::ShouldAutoArchive(13, expired, now, false, false, false, false, false, true));
  CHECK(!crescent::ShouldAutoArchive(12, base::Time(), now, false, false, false, false, false, true));
  CHECK(!crescent::ShouldAutoArchive(12, now + base::Hours(1), now, false, false, false, false, false, true));
  for (int protected_reason = 0; protected_reason < 6; ++protected_reason) {
    CHECK(!crescent::ShouldAutoArchive(12, expired, now,
        protected_reason == 0, protected_reason == 1, protected_reason == 2,
        protected_reason == 3, protected_reason == 4, protected_reason != 5));
  }
  CHECK(crescent::ShouldAutoArchive(24, now - base::Hours(24), now, false, false, false, false, false, true));
  CHECK(crescent::ShouldAutoArchive(168, now - base::Days(7), now, false, false, false, false, false, true));
  CHECK(crescent::ShouldAutoArchive(720, now - base::Days(30), now, false, false, false, false, false, true));
  std::cout << "AUTO_ARCHIVE_PROTECTION_POLICY_PASS\n";
  base::CommandLine::Init(argc, argv);
  base::SingleThreadTaskExecutor task_executor;
  base::DictValue first, second;
  CHECK(!crescent::CreateSpace(first, u" \t\n "));
  CHECK(first.empty());
  CHECK(!crescent::CreateSpace(first, std::u16string(257, u'a')));
  CHECK(first.empty());
  CHECK(!crescent::CreateSpace(first, u"Bad\nName"));
  CHECK(first.empty());
  const auto work = crescent::CreateSpace(first, u"  Work 😄  ");
  CHECK(work);
  CHECK(crescent::IsValidWorkspaceRegistry(first));
  CHECK_EQ(first.FindList("spaces")->size(), 2u);
  {
    // A stand-in Space (a joined Mac's place to open pages in, not sent to the Hub): the same name or the same icon again is not a change and keeps it; a real rename or icon is the person's and takes it off.
    base::DictValue standin = first.Clone();
    auto set_flag = [&](base::DictValue& data) { for (auto& v : *data.FindList("spaces")) if (*v.GetDict().FindString("id") == *work) v.GetDict().Set(crescent::kSpaceStandInKey, true); };
    auto flagged = [&](const base::DictValue& data) { for (const auto& v : *data.FindList("spaces")) if (*v.GetDict().FindString("id") == *work) return crescent::IsStandInSpaceRecord(v.GetDict()); return false; };
    set_flag(standin);
    CHECK(flagged(standin));
    const std::u16string name = base::UTF8ToUTF16(*(*standin.FindList("spaces"))[1].GetDict().FindString("name"));
    CHECK(crescent::RenameSpace(standin, *work, name));
    CHECK(flagged(standin));  // accepting Rename with the same name does not make it theirs
    CHECK(crescent::RenameSpace(standin, *work, u"Reading"));
    CHECK(!flagged(standin));  // a real rename does
    standin = first.Clone();
    set_flag(standin);
    CHECK(crescent::SetSpaceIcon(standin, *work, u"💼"));
    CHECK(!flagged(standin));  // a new icon does
    set_flag(standin);
    CHECK(crescent::SetSpaceIcon(standin, *work, u"💼"));
    CHECK(flagged(standin));  // the same icon again does not
    // The Default dot sends "" while the record has no icon key: that is no change either.
    standin = first.Clone();
    set_flag(standin);
    CHECK(crescent::SetSpaceIcon(standin, *work, u""));
    CHECK(flagged(standin));
  }
  {
    const auto saved=first.Clone();
    CHECK(!crescent::SetSpaceIcon(first,*work,u"not-an-icon"));
    CHECK(!crescent::SetSpaceIcon(first,"missing",u"💼"));
    CHECK(first==saved);
    for(auto icon:crescent::kSpaceIcons) {
      CHECK(crescent::SetSpaceIcon(first,*work,icon));
      CHECK(crescent::SpaceIcon((*first.FindList("spaces"))[1].GetDict())==icon);
      CHECK(*(*first.FindList("spaces"))[1].GetDict().FindString("id")==*work);
      CHECK(crescent::IsValidWorkspaceRegistry(first));
    }
    CHECK(crescent::SetSpaceIcon(first,*work,u""));
    // Imported emoji beyond the picker: ZWJ sequences, flags, keycaps, skin
    // tones. Text, mixed text and over-long input are refused.
    for(std::u16string_view icon:{u"⚾",u"🗂️",u"👩‍💻",u"🇸🇬",u"1️⃣",u"#⃣",u"👍🏽",u"🏳️‍🌈",u"✈️",u"🏴󠁧󠁢󠁳󠁣󠁴󠁿",u"👨🏽‍💻"}) {
      CHECK(crescent::IsSpaceIcon(icon));
      CHECK(crescent::SetSpaceIcon(first,*work,icon));
      CHECK(crescent::SpaceIcon((*first.FindList("spaces"))[1].GetDict())==icon);
    }
    for(std::u16string_view icon:{u"a",u"1",u"🚀x",u"x🚀",u" ",u"🚀 🚀",u"🚀🚀🚀🚀🚀🚀🚀🚀🚀",
        u"🚀🚀",u"1🚀",u"1⃣🚀",u"🇸🇬🇸",u"🇸",u"🚀\u200d",u"\u200d🚀",u"🏽",u"️",u"🏴󠁧󠁢"})
      CHECK(!crescent::IsSpaceIcon(icon));
    CHECK(crescent::SetSpaceIcon(first,*work,u""));
    std::cout << "SPACE_ICON_CHOICES_IDENTITY_AND_INVALID_INPUT_PASS\n";
  }

  CHECK_EQ(*(*first.FindList("spaces"))[1].GetDict().FindString("name"), "Work 😄");
  CHECK_EQ(*(*first.FindList("spaces"))[1].GetDict().FindString("id"), *work);
  CHECK(second.empty());
  const auto other = crescent::CreateSpace(second, u"Work 😄");
  CHECK(other);
  CHECK_NE(*work, *other);
  CHECK_NE(*(*first.FindList("spaces"))[0].GetDict().FindString("id"),
           *(*second.FindList("spaces"))[0].GetDict().FindString("id"));
  auto parsed = base::JSONReader::Read(*base::WriteJson(first), base::JSON_PARSE_RFC);
  CHECK(parsed && parsed->is_dict());
  CHECK_EQ(parsed->GetDict(), first);
  CHECK(crescent::IsValidWorkspaceRegistry(parsed->GetDict()));
  first.Set("future_field", "keep");
  CHECK(crescent::CreateSpace(first, u"Work 😄"));  // IDs, not labels, define identity.
  CHECK_EQ(*first.FindString("future_field"), "keep");
  CHECK_EQ(first.FindList("spaces")->size(), 3u);
  const auto unchanged = first.Clone();
  CHECK(!crescent::CreateSpace(first, u""));
  CHECK_EQ(first, unchanged);
  for (int invalid : {0, 2, 99}) {
    auto newer = first.Clone(); newer.Set("version", invalid);
    const auto before = newer.Clone();
    CHECK(!crescent::CreateSpace(newer, u"Cannot overwrite"));
    CHECK_EQ(newer, before);
  }
  {
    // A deleted Space's pages go under the Profile's main Space: the first in registry order that is not the deleted one (owner decision 2026-12-06).
    const auto& spaces = *first.FindList("spaces");
    const std::string a = *spaces[0].GetDict().FindString("id"), b = *spaces[1].GetDict().FindString("id"), c = *spaces[2].GetDict().FindString("id");
    CHECK_EQ(crescent::MainSpaceExcept(first, b), a);
    CHECK_EQ(crescent::MainSpaceExcept(first, c), a);
    CHECK_EQ(crescent::MainSpaceExcept(first, a), b);  // the first Space itself goes: the next one takes over
    CHECK_EQ(crescent::MainSpaceExcept(first, "not-a-space"), a);
    base::DictValue only; CHECK(crescent::InitializeWorkspaceRegistry(only));
    CHECK(crescent::MainSpaceExcept(only, *(*only.FindList("spaces"))[0].GetDict().FindString("id")).empty());  // the last Space has no one to hand its pages to
    CHECK(crescent::MainSpaceExcept(base::DictValue(), a).empty());
    base::DictValue invalid_registry; invalid_registry.Set("version", 1); invalid_registry.Set("spaces", "wrong type");
    CHECK(crescent::MainSpaceExcept(invalid_registry, a).empty());
  }
  auto duplicate = first.Clone();
  duplicate.FindList("spaces")->Append((*duplicate.FindList("spaces"))[0].Clone());
  CHECK(!crescent::IsValidWorkspaceRegistry(duplicate));
  const auto duplicate_before = duplicate.Clone();
  CHECK(!crescent::CreateSpace(duplicate, u"Cannot overwrite"));
  CHECK_EQ(duplicate, duplicate_before);
  base::DictValue malformed; malformed.Set("version", 1); malformed.Set("spaces", "wrong type");
  CHECK(!crescent::IsValidWorkspaceRegistry(malformed));
  for (char16_t invalid : {char16_t(0xFDD0), char16_t(0xFFFF), char16_t(0xD800)}) {
    auto stable = first.Clone();
    CHECK(!crescent::CreateSpace(stable, std::u16string(1, invalid)));
    CHECK_EQ(stable, first);
  }
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  crescent::RegisterWorkspacePrefs(registry.get());
  auto user = base::MakeRefCounted<InMemoryPrefStore>();
  auto recommended = base::MakeRefCounted<InMemoryPrefStore>();
  auto managed = base::MakeRefCounted<InMemoryPrefStore>();
  PrefServiceFactory factory;
  factory.set_user_prefs(user); factory.set_recommended_prefs(recommended); factory.set_managed_prefs(managed);
  auto prefs = factory.Create(registry);
  CHECK(crescent::EffectiveAutoArchiveHours(prefs.get()) == 12);
  user->SetValue(crescent::kAutoArchiveHours, base::Value("never"), 0);
  CHECK(!crescent::EffectiveAutoArchiveHours(prefs.get()));
  user->SetValue(crescent::kAutoArchiveHours, base::Value(13), 0);
  CHECK(!crescent::EffectiveAutoArchiveHours(prefs.get()));
  user->SetValue(crescent::kAutoArchiveHours, base::Value(0), 0);
  CHECK(crescent::EffectiveAutoArchiveHours(prefs.get()) == 0);
  user->SetValue(crescent::kAutoArchiveHours, base::Value(24), 0);
  CHECK(crescent::EffectiveAutoArchiveHours(prefs.get()) == 24);
  std::cout << "AUTO_ARCHIVE_CORRUPT_PREF_GUARD_PASS\n";
  // A stored value of the removed page-top drag setting is cleared at startup (patch 0008).
  user->SetValue(crescent::kObsoleteWebpageTopDragPref, base::Value(false), 0);
  CHECK(prefs->HasPrefPath("crescent.webpage_top_drag"));
  crescent::ClearObsoleteWorkspacePrefs(prefs.get());
  CHECK(!prefs->HasPrefPath("crescent.webpage_top_drag"));
  CHECK(!user->GetValue("crescent.webpage_top_drag", nullptr));
  std::cout << "OBSOLETE_PREF_CLEARED_PASS\n";
  {
    // The themes' defaults, once for each Profile. First a stored grain 55 or glow 60 (what every build wrote out, picked or not) becomes 20 or 35; then every
    // stored grain, glow, scheme and texture that is the theme's own goes.
    crescent::UserTheme inherits, own_numbers;
    inherits.id = "inherits";
    inherits.rules = own_numbers.rules = crescent::Theme::kAfterglow;
    own_numbers.id = "own-numbers";
    own_numbers.data.grain = 55;
    own_numbers.data.glow = 10;
    own_numbers.data.scheme = crescent::ThemeScheme::kDark;
    own_numbers.data.texture = crescent::SidebarTexture::kDots;
    inherits.data.loaded = own_numbers.data.loaded = true;
    std::vector<crescent::UserTheme> themes;
    themes.push_back(std::move(inherits));
    themes.push_back(std::move(own_numbers));
    crescent::SetUserThemes(std::move(themes));
    auto read = [](std::string_view json) { return *base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC); };
    auto fresh_registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterWorkspacePrefs(fresh_registry.get());
    auto store = base::MakeRefCounted<InMemoryPrefStore>();
    PrefServiceFactory fresh;
    fresh.set_user_prefs(store);
    auto profile = fresh.Create(fresh_registry);
    profile->SetDict(crescent::kThemeOptionsPref, read(R"({
        "prism": {"grain": 55, "glow": 60, "scheme": "auto", "texture": "theme", "later": {"grain": 55}},
        "afterglow": {"grain": 54, "glow": 61, "preset": "sage"},
        "lumen": {"grain": 55, "glow": 61},
        "eclipse": {"grain": "55", "glow": 60.5},
        "meridian": 55,
        "gone": {"grain": 55, "glow": 60, "rules": "lumen", "name": "Gone", "preset": "p", "custom1": "#010203"},
        "inherits": {"grain": 55, "glow": 60, "rules": "afterglow"},
        "own-numbers": {"grain": 55, "glow": 60, "scheme": "auto", "texture": "dots", "rules": "afterglow"}})"));
    base::DictValue spaces = first.Clone();
    auto& records = *spaces.FindList("spaces");
    records[0].GetDict().Set("look", read(R"({"theme": "afterglow", "grain": 55, "glow": 60, "preset": "sage", "later": 55})"));
    records[1].GetDict().Set("look", read(R"({"theme": "prism", "grain": 0, "glow": 60})"));
    records[2].GetDict().Set("look", read(R"({"grain": 55, "glow": 60})"));  // names no theme: not a look
    // A theme that writes 55 of its own, and one that is not on this computer: both looks stay as they are.
    for (const char* look : {R"({"theme": "own-numbers", "rules": "afterglow", "grain": 55, "glow": 60})", R"({"theme": "gone", "rules": "lumen", "grain": 55, "glow": 60})"}) {
      base::DictValue record = records[2].GetDict().Clone();
      record.Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString());
      record.Set("name", "More " + base::NumberToString(records.size()));
      record.Set("look", read(look));
      records.Append(std::move(record));
    }
    CHECK(crescent::IsValidWorkspaceRegistry(spaces));
    profile->SetDict(crescent::kWorkspaceRegistryPref, spaces.Clone());
    crescent::ClearObsoleteWorkspacePrefs(profile.get());
    CHECK_EQ(profile->GetDict(crescent::kThemeOptionsPref), read(R"({
        "prism": {"later": {"grain": 55}},
        "afterglow": {"grain": 54, "glow": 61, "preset": "sage"},
        "lumen": {"glow": 61},
        "eclipse": {"grain": "55", "glow": 60.5},
        "meridian": 55,
        "gone": {"grain": 55, "glow": 60, "rules": "lumen", "name": "Gone", "preset": "p", "custom1": "#010203"},
        "inherits": {"rules": "afterglow"},
        "own-numbers": {"glow": 60, "scheme": "auto", "rules": "afterglow"}})"));
    records[0].GetDict().Set("look", read(R"({"theme": "afterglow", "preset": "sage", "later": 55})"));
    records[1].GetDict().Set("look", read(R"({"theme": "prism", "grain": 0})"));
    records[3].GetDict().Set("look", read(R"({"theme": "own-numbers", "rules": "afterglow", "glow": 60})"));
    CHECK_EQ(profile->GetDict(crescent::kWorkspaceRegistryPref), spaces);
    CHECK_EQ(profile->GetInteger(crescent::kThemeDefaultsVersionPref), 2);
    // Never again: what is stored from now on stays, a value the theme's file has since taken included.
    const base::DictValue picked = read(R"({"prism": {"grain": 55, "glow": 35}})");
    profile->SetDict(crescent::kThemeOptionsPref, picked.Clone());
    records[0].GetDict().Set("look", read(R"({"theme": "afterglow", "grain": 55, "glow": 60})"));
    profile->SetDict(crescent::kWorkspaceRegistryPref, spaces.Clone());
    crescent::ClearObsoleteWorkspacePrefs(profile.get());
    CHECK_EQ(profile->GetDict(crescent::kThemeOptionsPref), picked);
    CHECK_EQ(profile->GetDict(crescent::kWorkspaceRegistryPref), spaces);
    // A Profile that had the first step only takes the second only: a 55 it holds was picked.
    profile->SetInteger(crescent::kThemeDefaultsVersionPref, 1);
    profile->SetDict(crescent::kThemeOptionsPref, read(R"({"prism": {"grain": 55, "glow": 35}})"));
    crescent::ClearObsoleteWorkspacePrefs(profile.get());
    CHECK_EQ(profile->GetDict(crescent::kThemeOptionsPref), read(R"({"prism": {"grain": 55}})"));
    CHECK_EQ(profile->GetInteger(crescent::kThemeDefaultsVersionPref), 2);
    // A Profile with nothing stored gets only the mark, and a registry that is not valid is left as it is.
    auto empty_store = base::MakeRefCounted<InMemoryPrefStore>();
    PrefServiceFactory empty;
    empty.set_user_prefs(empty_store);
    auto empty_registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterWorkspacePrefs(empty_registry.get());
    auto untouched = empty.Create(empty_registry);
    const base::Value broken(read(R"({"version": 1, "spaces": "wrong type"})"));
    empty_store->SetValue(crescent::kWorkspaceRegistryPref, broken.Clone(), 0);
    crescent::ClearObsoleteWorkspacePrefs(untouched.get());
    CHECK(!untouched->HasPrefPath(crescent::kThemeOptionsPref));
    CHECK_EQ(untouched->GetDict(crescent::kWorkspaceRegistryPref), broken.GetDict());
    CHECK_EQ(untouched->GetInteger(crescent::kThemeDefaultsVersionPref), 2);
    // A managed registry is left as it is, and so is the Profile's own copy under it.
    auto managed_store = base::MakeRefCounted<InMemoryPrefStore>();
    auto user_store = base::MakeRefCounted<InMemoryPrefStore>();
    PrefServiceFactory policy;
    policy.set_user_prefs(user_store);
    policy.set_managed_prefs(managed_store);
    auto policy_registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterWorkspacePrefs(policy_registry.get());
    base::DictValue loud = first.Clone();
    (*loud.FindList("spaces"))[0].GetDict().Set("look", read(R"({"theme": "afterglow", "grain": 55, "glow": 60})"));
    base::DictValue own = loud.Clone();
    (*own.FindList("spaces"))[0].GetDict().Set("name", "Own copy");
    managed_store->SetValue(crescent::kWorkspaceRegistryPref, base::Value(loud.Clone()), 0);
    user_store->SetValue(crescent::kWorkspaceRegistryPref, base::Value(own.Clone()), 0);
    auto managed_profile = policy.Create(policy_registry);
    crescent::ClearObsoleteWorkspacePrefs(managed_profile.get());
    CHECK_EQ(managed_profile->GetDict(crescent::kWorkspaceRegistryPref), loud);
    const base::Value* under = nullptr;
    CHECK(user_store->GetValue(crescent::kWorkspaceRegistryPref, &under) && under->GetDict() == own);
    CHECK_EQ(managed_profile->GetInteger(crescent::kThemeDefaultsVersionPref), 2);
    crescent::SetUserThemes({});
    std::cout << "THEME_DEFAULTS_MIGRATION_PASS\n";
  }
  CHECK(crescent::HasWritableWorkspaceRegistry(prefs.get()));
  for (const base::Value& bad : {base::Value("malformed"), base::Value(base::ListValue())}) {
    const auto saved = bad.Clone();
    user->SetValue(crescent::kWorkspaceRegistryPref, bad.Clone(), 0);
    CHECK(!crescent::HasWritableWorkspaceRegistry(prefs.get()));
    const base::Value* raw = nullptr;
    CHECK(user->GetValue(crescent::kWorkspaceRegistryPref, &raw));
    CHECK_EQ(*raw, saved);
    // A valid recommended value must not mask malformed user data either.
    recommended->SetValue(crescent::kWorkspaceRegistryPref, base::Value(first.Clone()), 0);
    CHECK(!crescent::HasWritableWorkspaceRegistry(prefs.get()));
    recommended->RemoveValue(crescent::kWorkspaceRegistryPref, 0);
  }
  user->SetValue(crescent::kWorkspaceRegistryPref, base::Value(base::DictValue()), 0);
  CHECK(crescent::HasWritableWorkspaceRegistry(prefs.get()));
  prefs->SetDict(crescent::kWorkspaceRegistryPref, first.Clone());
  CHECK(crescent::HasWritableWorkspaceRegistry(prefs.get()));
  CHECK_EQ(prefs->GetDict(crescent::kWorkspaceRegistryPref), first);
  managed->SetValue(crescent::kWorkspaceRegistryPref, base::Value(base::DictValue()), 0);
  CHECK(!crescent::HasWritableWorkspaceRegistry(prefs.get()));
  base::DictValue initialized;
  CHECK(crescent::InitializeWorkspaceRegistry(initialized));
  const auto initialized_before = initialized.Clone();
  CHECK(crescent::InitializeWorkspaceRegistry(initialized));
  CHECK_EQ(initialized, initialized_before);  // Stable Home identity across windows.
  const std::string home_id = *(*initialized.FindList("spaces"))[0].GetDict().FindString("id");
  CHECK(crescent::RenameSpace(initialized, home_id, u"  My Home 🏠  "));
  CHECK_EQ(*(*initialized.FindList("spaces"))[0].GetDict().FindString("id"), home_id);
  CHECK_EQ(*(*initialized.FindList("spaces"))[0].GetDict().FindString("name"), "My Home 🏠");
  const auto target_before = first.Clone();
  const auto second_before = second.Clone();
  CHECK(crescent::RenameSpace(first, *work, u"  Renamed QA 🚀  "));
  CHECK_EQ(*(*first.FindList("spaces"))[1].GetDict().FindString("id"), *work);
  CHECK_EQ(*(*first.FindList("spaces"))[1].GetDict().FindString("name"), "Renamed QA 🚀");
  CHECK_EQ((*first.FindList("spaces"))[0], (*target_before.FindList("spaces"))[0]);
  CHECK_EQ((*first.FindList("spaces"))[2], (*target_before.FindList("spaces"))[2]);
  CHECK_EQ(second, second_before);
  CHECK_EQ(*first.FindString("future_field"), "keep");
  const auto renamed = first.Clone();
  CHECK(!crescent::RenameSpace(first, "missing-id", u"Cannot retarget"));
  CHECK(!crescent::RenameSpace(first, *work, u""));
  CHECK(!crescent::RenameSpace(first, *work, std::u16string(1, char16_t(0xFDD0))));
  CHECK_EQ(first, renamed);
  auto future = first.Clone(); future.Set("version", 2);
  const auto future_before = future.Clone();
  CHECK(!crescent::RenameSpace(future, *work, u"Cannot overwrite"));
  CHECK_EQ(future, future_before);
  CHECK_EQ(crescent::ResolveSpaceID(first, *work), *work);
  CHECK_EQ(crescent::ResolveSpaceID(first, "missing"), *(*first.FindList("spaces"))[0].GetDict().FindString("id"));
  CHECK(!crescent::HasSpaceID(first, "missing"));
  CHECK(!crescent::HasSpaceID(first, ""));
  CHECK(!crescent::HasSpaceID(second, *work));
  CHECK(crescent::ResolveSpaceID(future, *work).empty());
  CHECK_EQ(first, renamed); // Membership lookups preserve unknown data.
  CHECK(crescent::SpaceNeedsSurvivor("work", {{"home", false}, {"work", true}}));
  CHECK(!crescent::SpaceNeedsSurvivor("work", {{"work", true}}));
  CHECK(!crescent::SpaceNeedsSurvivor("work", {{"home", false}, {"work", true}, {"work", false}}));
  CHECK(!crescent::SpaceNeedsSurvivor("work", {{"home", true}, {"work", false}}));
  // No expanded candidates: prefer a collapsed survivor in this Space over
  // the physically adjacent foreign tab. Indices are after block removal.
  const auto fallback = [](std::string_view active, const std::vector<std::string>& spaces,
                           int start, int count) {
    return crescent::SpaceCloseFallback(static_cast<int>(spaces.size()), start, count,
                                       [&](int i) { return spaces[i] == active; });
  };
  CHECK(fallback("work", {"work", "work", "home"}, 1, 1) == 0);
  CHECK(fallback("work", {"work", "home", "work"}, 0, 1) == 1);
  CHECK(fallback("work", {"home", "work", "work", "work"}, 1, 2) == 1);
  CHECK(fallback("work", {"work", "work", "work", "home"}, 1, 2) == 0);
  CHECK(!fallback("work", {"work", "home"}, 0, 1));
  CHECK(!fallback("work", {"work", "work"}, 0, 2));
  CHECK(!fallback("work", {"work"}, -1, 1));
  CHECK(!fallback("work", {"work"}, 0, 2));
  std::cout << "SPACE_CLOSE_FALLBACK_PASS\n";
  std::map<std::string, std::string> window_one{{crescent::kSelectedSpaceKey, *work}, {"unknown", "keep"}};
  const auto window_before = window_one;
  CHECK(crescent::SelectedSpaceForRestore(first, window_one) == *work);
  CHECK(!crescent::SelectedSpaceForRestore(second, window_one));
  CHECK(!crescent::SelectedSpaceForRestore(future, window_one));
  CHECK(window_one == window_before);
  CHECK(!crescent::SelectedSpaceForRestore(first, {{crescent::kSelectedSpaceKey, "not-an-id"}}));
  CHECK(!crescent::SelectedSpaceForRestore(first, {{crescent::kSelectedSpaceKey, ""}}));
  CHECK(!crescent::SelectedSpaceForRestore(first, {}));
  auto window_two = window_one;
  window_two[crescent::kSelectedSpaceKey] = home_id;
  CHECK(crescent::SelectedSpaceForRestore(initialized, window_two) == home_id);
  CHECK(crescent::SelectedSpaceForRestore(first, window_one) == *work);
  CHECK(crescent::CanKeepRestoredSpaceSelection("home", "home", "home", std::string("home")));
  CHECK(crescent::CanKeepRestoredSpaceSelection("work", "work", "work", std::nullopt));
  CHECK(!crescent::CanKeepRestoredSpaceSelection("work", "work", "work", std::string("home")));
  CHECK(!crescent::CanKeepRestoredSpaceSelection("work", "home", "home", std::string("home")));
  CHECK(!crescent::CanKeepRestoredSpaceSelection("home", "home", "work", std::string("home")));
  const auto first_home = *(*first.FindList("spaces"))[0].GetDict().FindString("id");
  CHECK(crescent::IsValidSpaceMove(first, {first_home}, *work));
  CHECK(crescent::IsValidSpaceMove(first, {first_home, first_home}, *work));
  CHECK(!crescent::IsValidSpaceMove(first, {}, *work));
  CHECK(!crescent::IsValidSpaceMove(first, {first_home, *work}, *work));
  CHECK(!crescent::IsValidSpaceMove(first, {first_home}, first_home));
  CHECK(!crescent::IsValidSpaceMove(first, {first_home}, *other));
  CHECK(!crescent::IsValidSpaceMove(second, {first_home}, *work));
  CHECK(!crescent::IsValidSpaceMove(future, {first_home}, *work));
  CHECK_EQ(first, renamed);
  base::DictValue folders;
  CHECK(!crescent::CreateSidebarFolder(folders, first, *work, u"  "));
  CHECK(folders.empty());
  CHECK(!crescent::CreateSidebarFolder(folders, first, *other, u"Foreign Space"));
  CHECK(folders.empty());
  const auto folder = crescent::CreateSidebarFolder(folders, first, *work, u"  Reading 📚  ");
  CHECK(folder);
  CHECK(crescent::IsValidSidebarFolders(folders, first));
  CHECK(crescent::IsFolderInSpace(folders, first, *folder, *work));
  CHECK(!crescent::IsFolderInSpace(folders, first, *folder, first_home));
  CHECK(!crescent::IsValidSidebarFolders(folders, second));
  CHECK_EQ(*crescent::FindSidebarFolder(folders, *folder)->FindString("name"), "Reading 📚");
  folders.Set("future_field", "retain");
  auto roundtrip = base::JSONReader::Read(*base::WriteJson(folders), base::JSON_PARSE_RFC);
  CHECK(roundtrip && roundtrip->is_dict() && roundtrip->GetDict() == folders);
  const auto stable_folders = folders.Clone();
  CHECK(!crescent::CreateSidebarFolder(folders, first, *work, u"bad\nname"));
  CHECK_EQ(folders, stable_folders);
  auto corrupt_folders = folders.Clone(); corrupt_folders.Set("version", 99);
  const auto corrupt_before = corrupt_folders.Clone();
  CHECK(!crescent::CreateSidebarFolder(corrupt_folders, first, *work, u"Cannot overwrite"));
  CHECK_EQ(corrupt_folders, corrupt_before);
  auto duplicate_folders = folders.Clone();
  duplicate_folders.FindList("folders")->Append((*duplicate_folders.FindList("folders"))[0].Clone());
  CHECK(!crescent::IsValidSidebarFolders(duplicate_folders, first));
  auto invalid_parent = folders.Clone();
  (*invalid_parent.FindList("folders"))[0].GetDict().Set("parent_id", *folder);
  CHECK(!crescent::IsValidSidebarFolders(invalid_parent, first));
  CHECK(crescent::CreateSidebarFolder(folders, first, *work, u"Reading 📚"));
  CHECK_EQ(*folders.FindString("future_field"), "retain");
  CHECK_NE(*(*folders.FindList("folders"))[1].GetDict().FindString("id"), *folder);
  CHECK(crescent::HasWritableSidebarFolders(prefs.get()));
  user->SetValue(crescent::kSidebarFoldersPref, base::Value("wrong type"), 0);
  CHECK(!crescent::HasWritableSidebarFolders(prefs.get()));
  const base::Value* saved_bad_folders = nullptr;
  CHECK(user->GetValue(crescent::kSidebarFoldersPref, &saved_bad_folders));
  CHECK(saved_bad_folders->is_string());
  {
    // Damaged entries in the saved list (one is no dictionary, one lacks fields): readers pass them over, nothing is written, and the list keeps them.
    auto damaged = folders.Clone();
    const size_t good = damaged.FindList("folders")->size();
    damaged.FindList("folders")->Insert(damaged.FindList("folders")->begin(), base::Value("not a folder"));
    damaged.FindList("folders")->Append(7);
    damaged.FindList("folders")->Append(base::DictValue().Set("id", "11111111-1111-4111-8111-111111111111").Set("name", "No Space"));
    const auto as_saved = damaged.Clone();
    const auto ids = crescent::IndexSidebarFolderIDs(damaged, *work);
    CHECK(!ids.empty() && ids == crescent::IndexSidebarFolderIDs(folders, *work));
    CHECK_EQ(crescent::IndexSidebarFolderChildren(damaged, *work).at("").size(), crescent::IndexSidebarFolderChildren(folders, *work).at("").size());
    CHECK_EQ(crescent::SpaceFolders(damaged, *work).size(), crescent::SpaceFolders(folders, *work).size());
    size_t readable = 0;
    for (const auto& value : *damaged.FindList("folders")) readable += crescent::SidebarFolderRecord(value) ? 1 : 0;
    CHECK_EQ(readable, good);
    CHECK(!crescent::IsValidSidebarFolders(damaged, first));
    CHECK(!crescent::CreateSidebarFolder(damaged, first, *work, u"New"));
    CHECK(!crescent::RenameSidebarFolder(damaged, first, *folder, u"New"));
    CHECK(!crescent::SetSidebarFolderCollapsed(damaged, first, *folder, true));
    CHECK(!crescent::DeleteSidebarFolder(damaged, first, *folder));
    // Sync lets go of folders whose Space is gone, but never of what it cannot read.
    CHECK(!crescent::SidebarFoldersWithoutLostSpaces(folders, first));  // (nothing to let go of)
    auto lost = folders.Clone();
    lost.FindList("folders")->Append(crescent::NewSyncedSidebarFolder("22222222-2222-4222-8222-222222222222", "Lost", "33333333-3333-4333-8333-333333333333", ""));
    const auto repaired = crescent::SidebarFoldersWithoutLostSpaces(lost, first);
    CHECK(repaired && crescent::IsValidSidebarFolders(*repaired, first));
    CHECK_EQ(repaired->FindList("folders")->size(), good);
    CHECK(!crescent::SidebarFoldersWithoutLostSpaces(damaged, first));
    lost.FindList("folders")->Append("not a folder");
    CHECK(!crescent::SidebarFoldersWithoutLostSpaces(lost, first));
    CHECK_EQ(damaged, as_saved);
    std::cout << "SIDEBAR_FOLDER_DAMAGED_ENTRY_PASS\n";
  }
  auto nested = stable_folders.Clone();
  const auto parent_folder = crescent::CreateSidebarFolder(nested, first, *work, u"Research");
  const auto child_folder = crescent::CreateSidebarFolder(nested, first, *work, u"Article Links");
  const auto foreign_folder = crescent::CreateSidebarFolder(nested, first, first_home, u"Home only");
  CHECK(parent_folder && child_folder && foreign_folder);
  // A folder's place among its list's pins (sidebar_outline.h) is kept, is
  // validated, and is dropped when the folder moves to another list.
  for (auto& value : *nested.FindList("folders"))
    if (*value.GetDict().FindString("id") == *child_folder)
      crescent::WriteOutlinePlacement(value.GetDict(), {.before_pin = "pin-identity", .slot = 3});
  CHECK(crescent::IsValidSidebarFolders(nested, first));
  CHECK(crescent::ReadOutlinePlacement(*crescent::FindSidebarFolder(nested, *child_folder)).slot == 3);
  auto bad_place = nested.Clone();
  for (auto& value : *bad_place.FindList("folders"))
    if (*value.GetDict().FindString("id") == *child_folder) value.GetDict().Set(crescent::kFolderSlotKey, -4);
  CHECK(!crescent::IsValidSidebarFolders(bad_place, first));
  CHECK(crescent::MoveSidebarFolder(nested, first, *child_folder, *folder));
  CHECK(crescent::ReadOutlinePlacement(*crescent::FindSidebarFolder(nested, *child_folder)) ==
        crescent::OutlinePlacement());
  CHECK(crescent::MoveSidebarFolder(nested, first, *folder, *parent_folder));
  CHECK_EQ(*crescent::FindSidebarFolder(nested, *folder)->FindString("parent_id"), *parent_folder);
  CHECK_EQ(*crescent::FindSidebarFolder(nested, *child_folder)->FindString("parent_id"), *folder);
  CHECK(crescent::SidebarFolderPath(crescent::IndexSidebarFolders(nested), *child_folder) == u"Research / Reading 📚 / Article Links");
  CHECK_EQ(*nested.FindString("future_field"), "retain");
  const auto nested_before = nested.Clone();
  const auto root_candidates = crescent::SidebarFolderParentChoices(nested, first, *parent_folder);
  CHECK(root_candidates.empty()); // All others are descendants or another Space.
  const auto nested_candidates = crescent::SidebarFolderParentChoices(nested, first, *folder);
  CHECK_EQ(nested_candidates.size(), 1u);
  CHECK(nested_candidates.front().first.empty()); // Top level is the sole valid target.
  const auto indexed = crescent::IndexSidebarFolderChildren(nested, *work);
  CHECK_EQ(indexed.at("").size(), 1u);
  CHECK_EQ(*indexed.at("")[0]->FindString("id"), *parent_folder);
  CHECK_EQ(*indexed.at(*parent_folder)[0]->FindString("id"), *folder);
  CHECK_EQ(*indexed.at(*folder)[0]->FindString("id"), *child_folder);
  CHECK(!crescent::MoveSidebarFolder(nested, first, *parent_folder, *child_folder));
  CHECK(!crescent::MoveSidebarFolder(nested, first, *folder, *folder));
  CHECK(!crescent::MoveSidebarFolder(nested, first, *folder, *foreign_folder));
  CHECK(!crescent::MoveSidebarFolder(nested, first, *folder, "missing"));
  CHECK(!crescent::MoveSidebarFolder(nested, first, *folder, *parent_folder));
  CHECK_EQ(nested, nested_before);
  CHECK(crescent::MoveSidebarFolder(nested, first, *folder, ""));
  CHECK(crescent::FindSidebarFolder(nested, *folder)->FindString("parent_id")->empty());
  CHECK_EQ(*crescent::FindSidebarFolder(nested, *child_folder)->FindString("parent_id"), *folder);
  {
    // A folder that arrives by sync (a phone's, or the Hub's at linking) starts shut; one made here starts open, written as open. A record with no saved state reads as shut. Whether a folder is
    // open is this computer's own, so a rename, a move and a new place among the pins never change it, and it is a valid record (the sync apply path writes exactly this).
    const std::string synced_top = base::Uuid::GenerateRandomV4().AsLowercaseString();
    const std::string synced_sub = base::Uuid::GenerateRandomV4().AsLowercaseString();
    auto synced = nested.Clone();
    synced.FindList("folders")->Append(crescent::NewSyncedSidebarFolder(synced_top, "From phone", *work, ""));
    synced.FindList("folders")->Append(crescent::NewSyncedSidebarFolder(synced_sub, "Inside", *work, synced_top));
    CHECK(crescent::IsValidSidebarFolders(synced, first));
    CHECK(crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(synced, synced_top)));
    CHECK(crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(synced, synced_sub)));
    CHECK(*crescent::FindSidebarFolder(synced, synced_top)->FindBool("collapsed"));  // written, not just a missing key read as shut
    CHECK(!crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(synced, *parent_folder)));  // made here: open
    CHECK(crescent::FindSidebarFolder(synced, *parent_folder)->FindBool("collapsed") == false);  // written open, not a missing key
    CHECK(crescent::FindSidebarFolder(synced, *folder)->FindBool("collapsed") == false);
    CHECK(crescent::FindSidebarFolder(synced, *child_folder)->FindBool("collapsed") == false);
    {
      // A folder with no saved state at all (one an earlier build made, which wrote none) is shut.
      base::DictValue no_key;
      no_key.Set("id", "x");
      CHECK(crescent::IsSidebarFolderCollapsed(no_key));
      no_key.Set("collapsed", false);
      CHECK(!crescent::IsSidebarFolderCollapsed(no_key));
      no_key.Set("collapsed", true);
      CHECK(crescent::IsSidebarFolderCollapsed(no_key));
    }
    CHECK(crescent::RenameSidebarFolder(synced, first, synced_top, u"Renamed"));
    CHECK(crescent::MoveSidebarFolder(synced, first, synced_sub, ""));
    CHECK(crescent::MoveSidebarFolder(synced, first, synced_sub, synced_top));
    for (auto& value : *synced.FindList("folders"))
      if (*value.GetDict().FindString("id") == synced_top)
        crescent::WriteOutlinePlacement(value.GetDict(), {.before_pin = "pin-identity", .slot = 1});
    CHECK(crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(synced, synced_top)));
    CHECK(crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(synced, synced_sub)));
    CHECK_EQ(*crescent::FindSidebarFolder(synced, synced_top)->FindString("name"), "Renamed");
    CHECK(!crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(synced, *parent_folder)));
    // The person opening one is theirs, and sticks.
    CHECK(crescent::SetSidebarFolderCollapsed(synced, first, synced_top, false));
    CHECK(!crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(synced, synced_top)));
    CHECK(crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(synced, synced_sub)));
    // A link write run again (its first try saved): a folder here keeps its open or shut, an old record with no key reads
    // as shut, and a folder new to this computer starts shut.
    const std::string fresh = base::Uuid::GenerateRandomV4().AsLowercaseString();
    const auto replay_open = crescent::NewSyncedSidebarFolderKeeping(synced, synced_top, "Renamed", *work, "");
    const auto replay_shut = crescent::NewSyncedSidebarFolderKeeping(synced, synced_sub, "Inside", *work, synced_top);
    auto legacy = synced.Clone();
    for (auto& value : *legacy.FindList("folders"))
      if (*value.GetDict().FindString("id") == *parent_folder) value.GetDict().Remove("collapsed");
    CHECK(!crescent::FindSidebarFolder(legacy, *parent_folder)->Find("collapsed"));
    const auto replay_legacy = crescent::NewSyncedSidebarFolderKeeping(legacy, *parent_folder, "Legacy", *work, "");
    const auto replay_made_here = crescent::NewSyncedSidebarFolderKeeping(synced, *parent_folder, "Made here", *work, "");
    const auto replay_new = crescent::NewSyncedSidebarFolderKeeping(synced, fresh, "New here", *work, "");
    CHECK(!crescent::IsSidebarFolderCollapsed(replay_open));
    CHECK(crescent::IsSidebarFolderCollapsed(replay_shut));
    CHECK(crescent::IsSidebarFolderCollapsed(replay_legacy));
    CHECK(!crescent::IsSidebarFolderCollapsed(replay_made_here));
    CHECK(crescent::IsSidebarFolderCollapsed(replay_new));
    CHECK(crescent::IsSidebarFolderCollapsed(crescent::NewSyncedSidebarFolderKeeping(base::DictValue(), fresh, "Empty", *work, "")));
  }
  auto cyclic = nested_before.Clone();
  for (auto& value : *cyclic.FindList("folders"))
    if (*value.GetDict().FindString("id") == *parent_folder) value.GetDict().Set("parent_id", *child_folder);
  CHECK(!crescent::IsValidSidebarFolders(cyclic, first));
  const auto cyclic_before = cyclic.Clone();
  CHECK(!crescent::MoveSidebarFolder(cyclic, first, *folder, ""));
  CHECK_EQ(cyclic, cyclic_before);
  base::DictValue deep;
  std::vector<std::string> chain;
  for (size_t n = 0; n < crescent::kMaxSidebarFolderDepth + 2; ++n) {
    auto id = crescent::CreateSidebarFolder(deep, first, *work, u"Depth"); CHECK(id); chain.push_back(*id);
    if (n && n <= crescent::kMaxSidebarFolderDepth)
      CHECK(crescent::MoveSidebarFolder(deep, first, chain[n], chain[n-1]));
  }
  CHECK(crescent::IsValidSidebarFolders(deep, first));
  const auto deep_before = deep.Clone();
  const auto depth_candidates = crescent::SidebarFolderParentChoices(deep, first, chain.back());
  CHECK(std::ranges::none_of(depth_candidates, [&](const auto& c) { return c.first == chain[chain.size()-2]; }));
  CHECK(std::ranges::any_of(depth_candidates, [&](const auto& c) { return c.first == chain[chain.size()-3]; }));
  CHECK(!crescent::MoveSidebarFolder(deep, first, chain.back(), chain[chain.size()-2]));
  CHECK(!crescent::MoveSidebarFolder(deep, first, chain.front(), chain.back()));
  CHECK_EQ(deep, deep_before);
  CHECK(crescent::MoveSidebarFolder(deep, first, chain[3], ""));
  CHECK(crescent::IsValidSidebarFolders(deep, first));
  CHECK_EQ(*crescent::FindSidebarFolder(deep, chain[4])->FindString("parent_id"), chain[3]);
  auto race = stable_folders.Clone();
  auto race_parent = crescent::CreateSidebarFolder(race, first, *work, u"Captured destination");
  CHECK(race_parent);
  const auto captured_choices = crescent::SidebarFolderParentChoices(race, first, *folder);
  CHECK(std::ranges::any_of(captured_choices, [&](const auto& c) { return c.first == *race_parent; }));
  CHECK(crescent::MoveSidebarFolder(race, first, *race_parent, *folder));
  const auto changed_while_open = race.Clone();
  CHECK(!crescent::MoveSidebarFolder(race, first, *folder, *race_parent));
  CHECK_EQ(race, changed_while_open);
  CHECK(crescent::IsValidSidebarFolders(race, first));
  auto renamed_folders = nested_before.Clone();
  const auto rename_original = renamed_folders.Clone();
  CHECK(crescent::RenameSidebarFolder(renamed_folders, first, *folder, u"  Launch 🚀  "));
  auto expected_rename = rename_original.Clone();
  for (auto& value : *expected_rename.FindList("folders"))
    if (*value.GetDict().FindString("id") == *folder) value.GetDict().Set("name", "Launch 🚀");
  CHECK_EQ(renamed_folders, expected_rename);
  CHECK(!crescent::RenameSidebarFolder(renamed_folders, first, *folder, u"  "));
  CHECK(!crescent::RenameSidebarFolder(renamed_folders, first, "missing", u"Name"));
  CHECK_EQ(renamed_folders, expected_rename);
  CHECK(!crescent::RenameSidebarFolder(cyclic, first, *folder, u"Name"));
  auto collapse_state = nested_before.Clone();
  CHECK(!crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(collapse_state, *folder)));
  CHECK(crescent::SetSidebarFolderCollapsed(collapse_state, first, *folder, true));
  CHECK(crescent::SetSidebarFolderCollapsed(collapse_state, first, *parent_folder, true));
  CHECK(crescent::SetSidebarFolderCollapsed(collapse_state, first, *parent_folder, false));
  CHECK(crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(collapse_state, *folder)));
  CHECK(!crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(collapse_state, *parent_folder)));
  auto expected_collapse = nested_before.Clone();
  for (auto& value : *expected_collapse.FindList("folders")) {
    const auto& key = *value.GetDict().FindString("id");
    if (key == *folder || key == *parent_folder) value.GetDict().Set("collapsed", key == *folder);
  }
  CHECK_EQ(collapse_state, expected_collapse);
  const auto presented = crescent::IndexSidebarFolderIDs(collapse_state, *work);
  CHECK(presented.contains(*folder));  // Collapsed pins stay in their folder.
  CHECK(presented.contains(*child_folder));
  CHECK(presented.contains(*parent_folder));
  CHECK(!presented.contains(*foreign_folder));
  CHECK(!presented.contains(""));
  CHECK(!presented.contains("missing"));
  CHECK(crescent::IndexSidebarFolderIDs(collapse_state, "missing").empty());
  CHECK(crescent::IndexSidebarFolderIDs(base::DictValue(), *work).empty());
  // Each refresh gets a new owning snapshot, including after deletion/move.
  const auto preview = crescent::PreviewFolderIDs(collapse_state, first, *parent_folder, *work);
  CHECK(preview.contains(*parent_folder));
  CHECK(preview.contains(*folder));
  CHECK(preview.contains(*child_folder));
  CHECK(!preview.contains(*foreign_folder));
  CHECK(crescent::PreviewFolderIDs(collapse_state, first, *parent_folder, first_home).empty());
  CHECK(crescent::PreviewFolderIDs(collapse_state, first, "missing", *work).empty());
  auto invalid_preview = collapse_state.Clone();
  for (auto& value : *invalid_preview.FindList("folders"))
    if (*value.GetDict().FindString("id") == *parent_folder)
      value.GetDict().Set("parent_id", *child_folder);
  CHECK(crescent::PreviewFolderIDs(invalid_preview, first, *parent_folder, *work).empty());
  CHECK(crescent::FolderPreviewMatches(u"Straße – Design", u"https://example.test/docs", u"STRASSE"));
  CHECK(crescent::FolderPreviewMatches(u"Custom title", u"https://example.test/NOTES", u"notes"));
  CHECK(!crescent::FolderPreviewMatches(u"Custom title", u"https://example.test/notes", u"unrelated"));
  CHECK(crescent::FolderPreviewMatches(u"", u"", u""));
  // A pinned split view is one line naming its pages.
  CHECK(crescent::FolderPreviewLine({u"One"}) == u"One");
  CHECK(crescent::FolderPreviewLine({u"One", u"Two", u"Three"}) == u"One | Two | Three");
  std::cout << "FOLDER_PREVIEW_NESTING_SPACE_ISOLATION_CYCLE_AND_UNICODE_PASS\n";
  auto changed_folders = collapse_state.Clone();
  for (auto& value : *changed_folders.FindList("folders"))
    if (*value.GetDict().FindString("id") == *parent_folder)
      value.GetDict().Set("name", "Renamed parent");
  CHECK(crescent::IndexSidebarFolderIDs(changed_folders, *work) == presented);
  changed_folders.Set("folders", base::ListValue());
  CHECK(crescent::IndexSidebarFolderIDs(changed_folders, *work).empty());
  CHECK(presented.contains(*folder));
  std::cout << "FOLDER_PRESENTATION_SNAPSHOT_PASS\n";
  {
    auto reveal=nested.Clone();
    CHECK(crescent::SetSidebarFolderCollapsed(reveal,first,*parent_folder,true));
    CHECK(crescent::SetSidebarFolderCollapsed(reveal,first,*folder,true));
    CHECK(crescent::SetSidebarFolderCollapsed(reveal,first,*child_folder,true));
    const auto before=reveal.Clone();
    CHECK(!crescent::ExpandSidebarFolderPath(reveal,second,*child_folder));
    CHECK(!crescent::ExpandSidebarFolderPath(reveal,first,"missing"));
    CHECK_EQ(reveal,before);
    CHECK(crescent::ExpandSidebarFolderPath(reveal,first,*child_folder));
    CHECK(!crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(reveal,*folder)));
    CHECK(!crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(reveal,*child_folder)));
    CHECK(crescent::IsSidebarFolderCollapsed(*crescent::FindSidebarFolder(reveal,*parent_folder)));
    std::cout << "LIBRARY_FOLDER_REVEAL_AND_PROFILE_GUARDS_PASS\n";
  }
  CHECK(!crescent::SetSidebarFolderCollapsed(collapse_state, first, "missing", true));
  CHECK_EQ(collapse_state, expected_collapse);
  for (auto& value : *collapse_state.FindList("folders"))
    if (*value.GetDict().FindString("id") == *folder) value.GetDict().Set("collapsed", "false");
  CHECK(!crescent::IsValidSidebarFolders(collapse_state, first));
  const auto invalid_collapsed = collapse_state.Clone();
  CHECK(!crescent::SetSidebarFolderCollapsed(collapse_state, first, *folder, false));
  CHECK_EQ(collapse_state, invalid_collapsed);
  using namespace sessions::tab_restore;
  const auto archive_space = base::Uuid::GenerateRandomV4().AsLowercaseString();
  auto archived_tab = [&](const std::string& space) {
    auto tab = std::make_unique<Tab>();
    tab->extra_data["space"] = space;
    tab->extra_data[crescent::kArchiveTabIdentityKey] = base::Uuid::GenerateRandomV4().AsLowercaseString();
    sessions::SerializedNavigationEntry nav;
    nav.set_virtual_url(GURL("https://example.test/archived"));
    nav.set_title(u"Synthetic archived page");
    tab->navigations.push_back(nav);
    return tab;
  };
  auto archive_tab = archived_tab(archive_space);
  CHECK(crescent::EntryArchiveReason(*archive_tab) == crescent::ArchiveReason::kUnknown);
  archive_tab->extra_data[crescent::kArchiveReasonKey] = "auto";
  CHECK(crescent::EntryArchiveReason(*archive_tab) == crescent::ArchiveReason::kAutomatic);
  archive_tab->extra_data[crescent::kArchiveReasonKey] = "manual";
  CHECK(crescent::EntryArchiveReason(*archive_tab) == crescent::ArchiveReason::kManual);
  const auto no_import = [](const std::string&, const std::string&) { return false; };
  CHECK(crescent::ArchiveMatchesSearch(*archive_tab, u"SYNTHETIC", no_import));
  CHECK(crescent::ArchiveMatchesSearch(*archive_tab, u"EXAMPLE.TEST", no_import));
  CHECK(!crescent::ArchiveMatchesSearch(*archive_tab, u"no-match", no_import));
  CHECK(crescent::ArchiveMatchesSearch(*archive_tab, u"", no_import));
  std::cout << "ARCHIVE_REASON_AND_SEARCH_PASS\n";
  // The Archive names a closed page by the name the person gave it, and finds
  // it by that name, its title or its address.
  {
    auto named = archived_tab(archive_space);
    CHECK(crescent::ArchivedEntryTitle(*named, no_import) == u"Synthetic archived page");
    named->extra_data[crescent::kPinNameKey] = "Quarterly Plan";
    CHECK(crescent::ArchivedEntryTitle(*named, no_import) == u"Quarterly Plan");
    CHECK(crescent::ArchiveMatchesSearch(*named, u"quarterly", no_import));
    CHECK(crescent::ArchiveMatchesSearch(*named, u"synthetic", no_import));
    CHECK(crescent::ArchiveMatchesSearch(*named, u"example.test", no_import));
    // A name an earlier build copied from an import is not one: not shown, not searched.
    const std::string identity = named->extra_data[crescent::kArchiveTabIdentityKey];
    const auto import_title = [&](const std::string& id, const std::string& name) {
      return id == identity && name == "Quarterly Plan";
    };
    CHECK(crescent::ArchivedEntryTitle(*named, import_title) == u"Synthetic archived page");
    CHECK(!crescent::ArchiveMatchesSearch(*named, u"quarterly", import_title));
    named->extra_data[crescent::kNamesGivenKey] = "1";  // This build writes only names that are given.
    CHECK(crescent::ArchivedEntryTitle(*named, import_title) == u"Quarterly Plan");
    named->extra_data[crescent::kPinNameKey] = "";
    named->navigations[0].set_title(u"");
    CHECK(crescent::ArchivedEntryTitle(*named, no_import) == u"example.test");
    // A split view names each page; a search finds any of them.
    sessions::tab_restore::Split pair;
    pair.tabs.push_back(archived_tab(archive_space));
    pair.tabs.push_back(archived_tab(archive_space));
    pair.tabs.back()->extra_data[crescent::kPinNameKey] = "Second Half";
    CHECK(crescent::ArchivedEntryTitle(pair, no_import) == u"Synthetic archived page | Second Half (2 tabs)");
    CHECK(crescent::ArchiveMatchesSearch(pair, u"second half", no_import));
    std::cout << "ARCHIVE_PAGE_NAMES_PASS\n";
  }
  CHECK(crescent::IsRestorableArchiveEntry(*archive_tab, "space", archive_space, {}));
  CHECK(!crescent::IsRestorableArchiveEntry(*archive_tab, "space", "other-space", {}));
  CHECK(!crescent::IsRestorableArchiveEntry(*archive_tab, "space", archive_space,
      {archive_tab->extra_data[crescent::kArchiveTabIdentityKey]}));
  archive_tab->pinned = true;
  CHECK(!crescent::IsRestorableArchiveEntry(*archive_tab, "space", archive_space, {}));
  archive_tab->pinned = false;
  archive_tab->extra_data[crescent::kArchiveTabIdentityKey] = "malformed";
  CHECK(!crescent::IsRestorableArchiveEntry(*archive_tab, "space", archive_space, {}));
  Split archive_split;
  archive_split.tabs.push_back(archived_tab(archive_space));
  archive_split.tabs.push_back(archived_tab(archive_space));
  CHECK(crescent::IsRestorableArchiveEntry(archive_split, "space", archive_space, {}));
  archive_split.tabs[0]->extra_data[crescent::kArchiveReasonKey] = "auto";
  archive_split.tabs[1]->extra_data[crescent::kArchiveReasonKey] = "manual";
  CHECK(crescent::EntryArchiveReason(archive_split) == crescent::ArchiveReason::kUnknown);
  archive_split.tabs[1]->extra_data[crescent::kArchiveReasonKey] = "auto";
  CHECK(crescent::EntryArchiveReason(archive_split) == crescent::ArchiveReason::kAutomatic);
  const auto live_member = archive_split.tabs[1]->extra_data[crescent::kArchiveTabIdentityKey];
  CHECK(!crescent::IsRestorableArchiveEntry(archive_split, "space", archive_space, {live_member}));
  archive_split.tabs[1]->extra_data["space"] = "other-space";
  CHECK(!crescent::IsRestorableArchiveEntry(archive_split, "space", archive_space, {}));
  Group archive_group;
  archive_group.tabs.push_back(archived_tab(archive_space));
  archive_group.tabs.push_back(archived_tab(archive_space));
  CHECK(crescent::IsRestorableArchiveEntry(archive_group, "space", archive_space, {}));
  const auto already_open_group = base::Uuid::GenerateRandomV4();
  archive_group.saved_group_id = already_open_group;
  crescent::ArchiveSavedGroups backing_groups;
  backing_groups[already_open_group] = {false, {GURL("https://example.test/archived"), GURL("https://example.test/archived")}};
  CHECK(crescent::IsRestorableArchiveEntry(archive_group, "space", archive_space, {}, {}, backing_groups));
  backing_groups[already_open_group].urls.pop_back();
  CHECK(!crescent::IsRestorableArchiveEntry(archive_group, "space", archive_space, {}, {}, backing_groups));
  backing_groups[already_open_group].urls.push_back(GURL("https://example.test/changed"));
  CHECK(!crescent::IsRestorableArchiveEntry(archive_group, "space", archive_space, {}, {}, backing_groups));
  backing_groups[already_open_group].urls[1] = GURL("https://example.test/archived");
  backing_groups[already_open_group].open = true;
  CHECK(!crescent::IsRestorableArchiveEntry(archive_group, "space", archive_space, {}, {}, backing_groups));
  backing_groups[already_open_group].open = false;
  archive_tab = archived_tab(archive_space);
  archive_tab->saved_group_id = already_open_group;
  CHECK(!crescent::IsRestorableArchiveEntry(*archive_tab, "space", archive_space, {}, {}, backing_groups));
  std::cout << "ARCHIVE_SAVED_GROUP_BACKING_VALIDATION_PASS\n";
  // Every closed page is listed, in a tab group or not: a page closed out of a
  // group on its own, whether the group still holds a page at its address or
  // not, and open or closed; not a closed group's page that the group, open now,
  // holds.
  {
    const auto listed = [&](const Entry& entry, const std::set<base::Uuid>& open,
                            const crescent::ArchiveSavedGroups& groups) {
      return crescent::ListedArchivePages(entry, "space", archive_space, {}, open, groups).size();
    };
    crescent::ArchiveSavedGroups holds{{already_open_group, {false, {GURL("https://example.test/archived")}}}};
    crescent::ArchiveSavedGroups lacks{{already_open_group, {false, {GURL("https://example.test/other")}}}};
    CHECK(crescent::SavedGroupHolds(*archive_tab, holds));
    CHECK(!crescent::SavedGroupHolds(*archive_tab, lacks));
    CHECK(!crescent::SavedGroupHolds(*archive_tab, {}));
    CHECK_EQ(listed(*archive_tab, {}, holds), 1u);
    CHECK_EQ(listed(*archive_tab, {}, lacks), 1u);
    CHECK_EQ(listed(*archive_tab, {already_open_group}, lacks), 1u);
    CHECK_EQ(listed(*archive_tab, {already_open_group}, holds), 1u);
    holds[already_open_group].open = true;
    lacks[already_open_group].open = true;
    CHECK_EQ(listed(*archive_tab, {}, holds), 1u);
    CHECK_EQ(listed(*archive_tab, {}, lacks), 1u);
    // The Archive offers a group's pages it can't offer as one whole group.
    Group changed;
    changed.tabs.push_back(archived_tab(archive_space));
    changed.tabs.push_back(archived_tab(archive_space));
    changed.tabs[1]->navigations[0].set_virtual_url(GURL("https://example.test/second"));
    changed.saved_group_id = already_open_group;
    changed.tabs[0]->saved_group_id = already_open_group;
    changed.tabs[1]->saved_group_id = already_open_group;
    CHECK_EQ(crescent::ArchiveOfferedPages(changed, "space", archive_space, {}, {}, holds).size(), 1u);
    CHECK_EQ(crescent::ArchiveOfferedPages(changed, "space", archive_space, {}, {}, lacks).size(), 2u);
    std::cout << "ARCHIVE_GROUPED_PAGES_LISTED_PASS\n";
  }
  // Pages back with their saved group (archive_policy.h PagesBackWithGroup):
  // each page the opened group holds answers for one closed page at its address,
  // the last closed first.
  {
    const auto saved = base::Uuid::GenerateRandomV4();
    const GURL one_at("https://example.test/archived"), two_at("https://example.test/second");
    const base::Time opened = base::Time::Now();
    const auto member = [&](const GURL& at) {
      auto tab = archived_tab(archive_space);
      tab->navigations[0].set_virtual_url(at);
      tab->saved_group_id = saved;
      tab->timestamp = opened - base::Minutes(1);
      return tab;
    };
    // Newest first: a page closed after the group opened, a window of one page,
    // a closed group of two, and an earlier page of the first address.
    std::vector<std::unique_ptr<Entry>> history;
    auto later = member(two_at);
    later->timestamp = opened + base::Seconds(1);
    history.push_back(std::move(later));
    auto window = std::make_unique<Window>();
    window->timestamp = opened - base::Seconds(10);
    window->tabs.push_back(member(two_at));
    history.push_back(std::move(window));
    auto group = std::make_unique<Group>();
    group->timestamp = opened - base::Seconds(20);
    group->saved_group_id = saved;
    group->tabs.push_back(member(one_at));
    group->tabs.push_back(member(two_at));
    group->tabs[1]->saved_group_id.reset();  // ... which the group's own names
    history.push_back(std::move(group));
    history.push_back(member(one_at));
    auto& closed = static_cast<Group&>(*history[2]);
    auto& earlier = static_cast<Tab&>(*history[3]);
    // A group holding tabs of an earlier build's records: addresses alone.
    const auto back = [&](std::vector<GURL> held, const base::Uuid& which) {
      return crescent::PagesBackWithGroup(history, which, {false, std::move(held)}, opened);
    };
    CHECK(back({one_at, two_at}, saved) == (std::set<SessionID>{closed.tabs[0]->id}));
    CHECK(back({one_at, two_at, two_at}, saved) == (std::set<SessionID>{closed.tabs[0]->id, closed.tabs[1]->id}));
    CHECK(back({one_at, one_at}, saved) == (std::set<SessionID>{closed.tabs[0]->id, earlier.id}));
    CHECK(back({two_at}, saved).empty());  // the window's page answers for it
    CHECK(back({}, saved).empty());
    CHECK(back({one_at, two_at, two_at}, base::Uuid::GenerateRandomV4()).empty());
    // One marked back is not offered, is as good as open, and answers for no
    // page the group holds after.
    closed.tabs[0]->extra_data[crescent::kBackWithGroupKey] = "1";
    CHECK(back({one_at}, saved) == (std::set<SessionID>{earlier.id}));
    const crescent::ArchiveSavedGroups shut{{saved, {false, {one_at, two_at}}}};
    CHECK(!crescent::IsRestorableArchiveEntry(closed, "space", archive_space, {}, {}, shut));
    auto offered = crescent::ArchiveOfferedPages(closed, "space", archive_space, {}, {}, shut);
    CHECK(offered.size() == 1u && offered[0] == closed.tabs[1].get());
    CHECK_EQ(crescent::OpenArchivePages(closed, {}, {}, shut), 1u);
    const auto known = [&](const std::string& id) { return id == archive_space; };
    CHECK_EQ(crescent::ArchiveSpaceOfEntry(closed, "space", known), archive_space);
    closed.tabs[1]->extra_data[crescent::kBackWithGroupKey] = "1";
    CHECK(crescent::ArchiveOfferedPages(closed, "space", archive_space, {}, {}, shut).empty());
    CHECK_EQ(crescent::OpenArchivePages(closed, {}, {}, shut), 2u);
    CHECK_EQ(crescent::ArchiveSpaceOfEntry(closed, "space", known), archive_space);
    // Records that name their tab in the group: back when the group holds that
    // tab, whatever it shows now, and not for another tab at the same address.
    {
      const auto named = [&](const GURL& at, const char* id) {
        auto tab = member(at);
        tab->extra_data[crescent::kSavedTabKey] = id;
        return tab;
      };
      std::vector<std::unique_ptr<Entry>> by_id;
      by_id.push_back(named(one_at, "closed-out-of-the-group"));
      auto whole = std::make_unique<Group>();
      whole->timestamp = opened - base::Seconds(20);
      whole->saved_group_id = saved;
      whole->tabs.push_back(named(one_at, "first-tab"));
      whole->tabs.push_back(named(two_at, "second-tab"));
      by_id.push_back(std::move(whole));
      by_id.push_back(member(one_at));  // an earlier build's
      auto& both = static_cast<Group&>(*by_id[1]);
      const auto marked_now = [&](std::vector<GURL> urls, std::vector<std::string> ids) {
        return crescent::PagesBackWithGroup(by_id, saved, {false, std::move(urls), std::move(ids)}, opened);
      };
      // The first tab, gone on to another address, and a tab at the first one's old address.
      CHECK(marked_now({two_at, one_at}, {"first-tab", "new-tab"}) ==
            (std::set<SessionID>{both.tabs[0]->id, static_cast<Tab&>(*by_id[2]).id}));
      CHECK(marked_now({one_at}, {"first-tab"}) == (std::set<SessionID>{both.tabs[0]->id}));
      CHECK(marked_now({one_at, two_at}, {"second-tab", "first-tab"}) ==
            (std::set<SessionID>{both.tabs[0]->id, both.tabs[1]->id}));
      both.tabs[0]->extra_data[crescent::kBackWithGroupKey] = "1";
      // A marked page still answers for its tab: no earlier build's record takes it.
      CHECK(marked_now({one_at}, {"first-tab"}).empty());
      const crescent::ArchiveSavedGroups holding{{saved, {false, {two_at}, {"closed-out-of-the-group"}}}};
      CHECK(crescent::SavedGroupHolds(static_cast<Tab&>(*by_id[0]), holding));
      CHECK(!crescent::SavedGroupHolds(*both.tabs[0], holding));
      CHECK(!crescent::SavedGroupHolds(*both.tabs[1], holding));  // at its address, but not it
    }
    std::cout << "ARCHIVE_BACK_WITH_GROUP_PASS\n";
    // A tab, a split view or a tab group closed out of a tab group is the
    // Archive's, of its Space, with the group open or closed.
    const crescent::ArchiveSavedGroups open_now{{saved, {true, {two_at}}}};
    CHECK_EQ(crescent::ArchiveSpaceOfEntry(earlier, "space", known), archive_space);
    CHECK_EQ(crescent::OpenArchivePages(earlier, {}, {saved}, open_now), 0u);
    Split pair;
    pair.tabs.push_back(member(one_at));
    pair.tabs.push_back(member(two_at));
    CHECK_EQ(crescent::ArchiveSpaceOfEntry(pair, "space", known), archive_space);
    CHECK_EQ(crescent::OpenArchivePages(pair, {}, {saved}, open_now), 0u);
    Group fresh;
    fresh.saved_group_id = saved;
    fresh.tabs.push_back(member(one_at));
    fresh.tabs.push_back(member(two_at));
    CHECK_EQ(crescent::ArchiveSpaceOfEntry(fresh, "space", known), archive_space);
    // Of a closed group's record, only what its saved group, open now, holds is
    // open; the rest is listed, and comes back into the group.
    fresh.tabs[0]->extra_data[crescent::kSavedTabKey] = "let-go";
    fresh.tabs[1]->extra_data[crescent::kSavedTabKey] = "held";
    const crescent::ArchiveSavedGroups stopped{{saved, {true, {two_at}, {"held"}}}};
    CHECK_EQ(crescent::OpenArchivePages(fresh, {}, {saved}, stopped), 1u);
    const auto left = crescent::ListedArchivePages(fresh, "space", archive_space, {}, {saved}, stopped);
    CHECK(left.size() == 1u && left[0] == fresh.tabs[0].get());
    CHECK(crescent::ComesBackIntoSavedGroup(*fresh.tabs[0], stopped.at(saved)));
    CHECK(!crescent::ComesBackIntoSavedGroup(*fresh.tabs[1], stopped.at(saved)));
    fresh.tabs[0]->extra_data[crescent::kBackWithGroupKey] = "1";
    CHECK(!crescent::ComesBackIntoSavedGroup(*fresh.tabs[0], stopped.at(saved)));
    fresh.tabs[0]->extra_data.erase(crescent::kBackWithGroupKey);
    fresh.tabs[0]->extra_data.erase(crescent::kSavedTabKey);  // an earlier build's
    CHECK(!crescent::ComesBackIntoSavedGroup(*fresh.tabs[0], stopped.at(saved)));
    std::cout << "ARCHIVE_GROUP_FRAGMENTS_HELD_PASS\n";
  }

  CHECK(!crescent::IsRestorableArchiveEntry(archive_group, "space", archive_space, {}, {already_open_group}));
  archive_group.saved_group_id.reset();
  archive_group.tabs[0]->saved_group_id = already_open_group;
  CHECK(!crescent::IsRestorableArchiveEntry(archive_group, "space", archive_space, {}, {already_open_group}));
  archive_group.tabs[0]->saved_group_id.reset();
  archive_group.tabs[1]->extra_data[crescent::kArchiveTabIdentityKey] = archive_group.tabs[0]->extra_data[crescent::kArchiveTabIdentityKey];
  CHECK(!crescent::IsRestorableArchiveEntry(archive_group, "space", archive_space, {}));
  Window archived_window;
  archived_window.tabs.push_back(archived_tab(archive_space));
  CHECK(!crescent::IsRestorableArchiveEntry(archived_window, "space", archive_space, {}));
  auto invalid_navigation = archived_tab(archive_space);
  invalid_navigation->navigations[0].set_virtual_url(GURL("javascript:alert(1)"));
  CHECK(!crescent::IsRestorableArchiveEntry(*invalid_navigation, "space", archive_space, {}));
  invalid_navigation->navigations.clear();
  CHECK(!crescent::IsRestorableArchiveEntry(*invalid_navigation, "space", archive_space, {}));
  std::cout << "LOCAL_ARCHIVE_SPACE_IDENTITY_AND_STRUCTURE_PASS\n";
  // Reopen Closed Tab, and a split view's pages one by one.
  {
    const auto known = [&](const std::string& id) { return id == archive_space; };
    const auto identity_of = [](const Tab& tab) { return tab.extra_data.at(crescent::kArchiveTabIdentityKey); };
    const auto space_of = [&](const Entry& entry) { return crescent::ArchiveSpaceOfEntry(entry, "space", known); };
    auto one = archived_tab(archive_space);
    Split two;
    two.tabs.push_back(archived_tab(archive_space));
    two.tabs.push_back(archived_tab(archive_space));
    // An entry's pages, each on its own: those not open, none pinned or of
    // another Space.
    auto pages = crescent::ListedArchivePages(two, "space", archive_space, {});
    CHECK_EQ(pages.size(), 2u);
    CHECK(pages[0] == two.tabs[0].get() && pages[1] == two.tabs[1].get());
    pages = crescent::ListedArchivePages(two, "space", archive_space, {identity_of(*two.tabs[0])});
    CHECK_EQ(pages.size(), 1u);
    CHECK(pages[0] == two.tabs[1].get());
    CHECK(crescent::ListedArchivePages(two, "space", "other-space", {}).empty());
    two.tabs[1]->pinned = true;
    pages = crescent::ListedArchivePages(two, "space", archive_space, {});
    CHECK(pages.size() == 1u && pages[0] == two.tabs[0].get());
    CHECK(space_of(two).empty());
    two.tabs[1]->pinned = false;
    // The Space an entry is the Archive's for, open or not.
    CHECK_EQ(space_of(*one), archive_space);
    CHECK_EQ(space_of(two), archive_space);
    auto elsewhere = archived_tab("space-that-is-gone");
    CHECK(space_of(*elsewhere).empty());
    one->pinned = true;
    CHECK(space_of(*one).empty());
    one->pinned = false;
    auto browser_page = archived_tab(archive_space);
    browser_page->navigations[0].set_virtual_url(GURL("chrome://settings/"));
    CHECK(space_of(*browser_page).empty());
    Window closed_window;
    closed_window.tabs.push_back(archived_tab(archive_space));
    CHECK(space_of(closed_window).empty());
    Group group;
    group.tabs.push_back(archived_tab(archive_space));
    const auto saved = base::Uuid::GenerateRandomV4();
    group.saved_group_id = saved;
    crescent::ArchiveSavedGroups open_group;
    open_group[saved] = {true, {GURL("https://example.test/archived")}};
    CHECK_EQ(space_of(group), archive_space);
    // How many of its pages are open already; all of an open saved group's.
    CHECK_EQ(crescent::OpenArchivePages(*one, {}), 0u);
    CHECK_EQ(crescent::OpenArchivePages(*one, {identity_of(*one)}), 1u);
    CHECK_EQ(crescent::OpenArchivePages(two, {identity_of(*two.tabs[1])}), 1u);
    group.tabs.push_back(archived_tab(archive_space));
    CHECK_EQ(crescent::OpenArchivePages(group, {}), 0u);
    CHECK_EQ(crescent::OpenArchivePages(group, {}, {saved}), 2u);
    CHECK_EQ(crescent::OpenArchivePages(group, {}, {}, open_group), 2u);
    // What one press makes of an entry.
    using Choice = crescent::ReopenChoice;
    using crescent::ReopenChoiceFor;
    CHECK(ReopenChoiceFor("", "a", 1, 0) == Choice::kAsChromium);
    CHECK(ReopenChoiceFor("", "a", 1, 1) == Choice::kAsChromium);
    CHECK(ReopenChoiceFor("b", "a", 1, 0) == Choice::kPass);
    CHECK(ReopenChoiceFor("b", "a", 2, 1) == Choice::kPass);
    CHECK(ReopenChoiceFor("a", "a", 1, 0) == Choice::kHere);
    CHECK(ReopenChoiceFor("a", "a", 3, 0) == Choice::kHere);
    CHECK(ReopenChoiceFor("a", "a", 3, 1) == Choice::kRestHere);
    CHECK(ReopenChoiceFor("a", "a", 3, 3) == Choice::kPass);
    CHECK(ReopenChoiceFor("a", "a", 1, 1) == Choice::kPass);
    // A closed window is back once one of its Today pages is open again, as
    // after a quit, also with others of them closed or archived since.
    Window quit;
    quit.tabs.push_back(archived_tab(archive_space));
    quit.tabs.push_back(archived_tab(archive_space));
    quit.tabs.push_back(archived_tab("other-space"));
    quit.tabs[0]->pinned = true;
    const std::string pin = identity_of(*quit.tabs[0]), today = identity_of(*quit.tabs[1]),
                      in_work = identity_of(*quit.tabs[2]);
    CHECK(crescent::ClosedWindowIsBack(quit, {pin, today, in_work}));
    CHECK(crescent::ClosedWindowIsBack(quit, {pin, today}));
    CHECK(crescent::ClosedWindowIsBack(quit, {in_work}));
    // One the person closed: none of its Today pages is open, its pins or not.
    CHECK(!crescent::ClosedWindowIsBack(quit, {pin}));
    CHECK(!crescent::ClosedWindowIsBack(quit, {}));
    // A New Tab page left open at the quit and closed since leaves a window of
    // pins: back when all of them are open.
    const auto new_tab = [&](const char* url) {
      auto tab = archived_tab(archive_space);
      tab->navigations[0].set_virtual_url(GURL(url));
      return tab;
    };
    for (const char* url : {"chrome://newtab/", "chrome://new-tab-page/", "chrome://crescent-start/"}) {
      Window pins;
      pins.tabs.push_back(archived_tab(archive_space));
      pins.tabs.push_back(new_tab(url));
      pins.tabs[0]->pinned = true;
      CHECK(crescent::IsBlankNewTabPage(*pins.tabs[1]));
      CHECK(crescent::ClosedWindowIsBack(pins, {identity_of(*pins.tabs[0])}));
      CHECK(!crescent::ClosedWindowIsBack(pins, {}));
    }
    // A New Tab page with history behind it is a page to bring back, as is a
    // page browsed to from a New Tab page.
    auto walked = new_tab("chrome://newtab/");
    walked->navigations.insert(walked->navigations.begin(), quit.tabs[1]->navigations[0]);
    walked->current_navigation_index = 1;
    CHECK(!crescent::IsBlankNewTabPage(*walked));
    auto onwards = new_tab("chrome://newtab/");
    onwards->navigations.push_back(quit.tabs[1]->navigations[0]);
    onwards->current_navigation_index = 1;
    CHECK(!crescent::IsBlankNewTabPage(*onwards));
    CHECK(!crescent::IsBlankNewTabPage(*new_tab("chrome://settings/")));
    CHECK(!crescent::IsBlankNewTabPage(*quit.tabs[1]));
    // A window of pins alone is back with all of them open, and not before.
    Window pins;
    pins.tabs.push_back(archived_tab(archive_space));
    pins.tabs.push_back(archived_tab(archive_space));
    pins.tabs[0]->pinned = pins.tabs[1]->pinned = true;
    const std::set<std::string> both{identity_of(*pins.tabs[0]), identity_of(*pins.tabs[1])};
    CHECK(crescent::ClosedWindowIsBack(pins, both));
    CHECK(!crescent::ClosedWindowIsBack(pins, {identity_of(*pins.tabs[0])}));
    // A tab with no identity is not known to be open.
    pins.tabs[1]->extra_data.erase(crescent::kArchiveTabIdentityKey);
    CHECK(!crescent::ClosedWindowIsBack(pins, both));
    // A New Tab page counts for nothing by itself, open or not: with it open and
    // a pin that is not, the window is not back.
    {
      Window with_blank;
      with_blank.tabs.push_back(archived_tab(archive_space));
      with_blank.tabs.push_back(new_tab("chrome://newtab/"));
      with_blank.tabs[0]->pinned = true;
      CHECK(!crescent::ClosedWindowIsBack(with_blank, {identity_of(*with_blank.tabs[1])}));
      CHECK(crescent::ClosedWindowIsBack(
          with_blank, {identity_of(*with_blank.tabs[0]), identity_of(*with_blank.tabs[1])}));
      // A pin on the New Tab page is a pin.
      with_blank.tabs.push_back(new_tab("chrome://newtab/"));
      with_blank.tabs.back()->pinned = true;
      CHECK(!crescent::ClosedWindowIsBack(with_blank, {identity_of(*with_blank.tabs[0])}));
    }
    // One session restore has brought back is back whatever has become of its
    // pages since: closed, archived, or removed without a record.
    {
      Window restored;
      restored.tabs.push_back(archived_tab(archive_space));
      restored.tabs.push_back(archived_tab(archive_space));
      restored.tabs[0]->pinned = true;
      CHECK(!crescent::WindowCameBack(restored));
      CHECK(!crescent::ClosedWindowIsBack(restored, {}));
      restored.tabs[1]->extra_data[crescent::kWindowCameBackKey] = "1";
      CHECK(crescent::WindowCameBack(restored));
      CHECK(crescent::ClosedWindowIsBack(restored, {}));
      // The mark says nothing of an entry that is no window.
      auto page = archived_tab(archive_space);
      page->extra_data[crescent::kWindowCameBackKey] = "1";
      CHECK(!crescent::WindowCameBack(*page));
      CHECK(!crescent::ClosedWindowIsBack(*page, {}));
    }
    // New Tab pages alone, none open: the window comes back.
    Window blank;
    blank.tabs.push_back(new_tab("chrome://newtab/"));
    CHECK(!crescent::ClosedWindowIsBack(blank, {}));
    CHECK(!crescent::ClosedWindowIsBack(Window(), both));
    CHECK(!crescent::ClosedWindowIsBack(*one, {identity_of(*one)}));
    // Imported pages come back in time order; one with no time last, and none
    // before a window read back after a crash, which has no time.
    using crescent::ImportedReopensFirst;
    CHECK(ImportedReopensFirst(10, 5, /*entry_is_window=*/false));
    CHECK(ImportedReopensFirst(10, 5, true));
    CHECK(!ImportedReopensFirst(5, 10, false));
    CHECK(!ImportedReopensFirst(5, 5, false));
    CHECK(ImportedReopensFirst(5, 0, false));
    CHECK(!ImportedReopensFirst(5, 0, true));
    CHECK(!ImportedReopensFirst(0, 0, false));
    CHECK(!ImportedReopensFirst(0, 5, false));
    // The Archive offers a split view's pages, whole or not: what the panel
    // and an export list.
    {
      const auto offered = [&](const Entry& entry, const std::set<std::string>& open) {
        return crescent::ArchiveOfferedPages(entry, "space", archive_space, open).size();
      };
      CHECK_EQ(offered(*one, {}), 1u);
      CHECK_EQ(offered(*one, {identity_of(*one)}), 0u);
      CHECK_EQ(offered(two, {}), 2u);
      CHECK_EQ(offered(two, {identity_of(*two.tabs[0])}), 1u);
      CHECK_EQ(offered(two, {identity_of(*two.tabs[0]), identity_of(*two.tabs[1])}), 0u);
    }
    // The panel's cap counts entries: a split view's page rows go with its row.
    {
      using crescent::ArchivePanelCut;
      using Rows = std::pair<size_t, size_t>;  // shown, counted
      const auto cut = [](std::vector<bool> under, size_t cap) {
        const auto rows = ArchivePanelCut(under, cap);
        return Rows(rows.shown, rows.counted);
      };
      CHECK(cut({false, false}, 2) == Rows(2, 2));
      CHECK(cut({false, true, true, false}, 2) == Rows(4, 2));
      CHECK(cut({false, false, true, true}, 2) == Rows(4, 2));
      CHECK(cut({false, true, false, false, true}, 2) == Rows(3, 3));
      CHECK(cut({false, false, false, true}, 2) == Rows(2, 3));
      CHECK(cut({}, 2) == Rows(0, 0));
    }
    std::cout << "ARCHIVE_REOPEN_PASS\n";
  }
  std::cout << "SIDEBAR_FOLDER_COLLAPSE_PERSISTENCE_PASS\n";
  std::cout << "SIDEBAR_FOLDER_RENAME_IDENTITY_PASS\n";
  std::cout << "STALE_FOLDER_PARENT_REVALIDATION_PASS\n";
  std::cout << "SIDEBAR_FOLDER_NESTING_GUARDS_PASS\n";
  std::cout << "SIDEBAR_FOLDER_CREATE_AND_GUARDS_PASS\n";
  std::cout << "SPACE_MOVE_VALIDATION_PASS\n";
  std::cout << "RESTORED_SPACE_FOCUS_COMPATIBILITY_PASS\n";
  std::cout << "WINDOW_SPACE_SELECTION_RESTORE_PASS\n";
  std::cout << "SPACE_CLOSE_SURVIVOR_PASS\n";
  std::cout << "SPACE_MEMBERSHIP_RESOLUTION_PASS\n";
  std::cout << "SPACE_REGISTRY_CREATE_PASS\nPREF_SERVICE_CORRUPTION_GUARD_PASS\nSPACE_RENAME_IDENTITY_PASS\n";
  {
    // Space menu: colour, delete, export into a folder, adopt from a Profile.
    base::DictValue m_registry;
    CHECK(crescent::InitializeWorkspaceRegistry(m_registry));
    const auto m_home = *(*m_registry.FindList("spaces"))[0].GetDict().FindString("id");
    const auto m_work = *crescent::CreateSpace(m_registry, u"Work");
    base::DictValue m_folders;
    const auto m_top = *crescent::CreateSidebarFolder(m_folders, m_registry, m_work, u"Top");
    const auto m_inner = *crescent::CreateSidebarFolder(m_folders, m_registry, m_work, u"Inner");
    CHECK(crescent::MoveSidebarFolder(m_folders, m_registry, m_inner, m_top));
    const auto m_other = *crescent::CreateSidebarFolder(m_folders, m_registry, m_home, u"Home folder");
    CHECK(crescent::SpaceFolders(m_folders, m_work).size() == 2);
    CHECK(*crescent::SpaceFolders(m_folders, m_work)[0].GetDict().FindString("id") == m_top);

    CHECK(crescent::SetSpaceColor(m_registry, m_work, "#3366aa"));
    CHECK(*(*m_registry.FindList("spaces"))[1].GetDict().FindString("color") == "#3366AA");
    CHECK(!crescent::SetSpaceColor(m_registry, m_work, "blue"));
    CHECK(!crescent::SetSpaceColor(m_registry, m_work, "#12345"));
    CHECK(!crescent::SetSpaceColor(m_registry, "missing", "#123456"));
    CHECK(crescent::SetSpaceColor(m_registry, m_work, ""));
    CHECK(!(*m_registry.FindList("spaces"))[1].GetDict().FindString("color"));

    // Adopt into an empty Profile: new ids, m_folders follow.
    base::DictValue target_registry, target_folders;
    const auto adopted = crescent::AdoptSpace(target_registry, target_folders,
        (*m_registry.FindList("spaces"))[1].GetDict(), crescent::SpaceFolders(m_folders, m_work));
    CHECK(adopted && adopted->space_id != m_work && adopted->folder_ids.at(m_top) != m_top && adopted->folder_ids.at(m_inner) != m_inner);
    CHECK((*target_registry.FindList("spaces")).size() == 1);
    CHECK(crescent::IsValidSidebarFolders(target_folders, target_registry));
    CHECK(*crescent::FindSidebarFolder(target_folders, adopted->folder_ids.at(m_inner))->FindString("parent_id") == adopted->folder_ids.at(m_top));
    // What the old Space was to sync does not go along: another thing on the Hub, and a Space of the person's.
    {
      auto noted = (*m_registry.FindList("spaces"))[1].GetDict().Clone();
      noted.Set(crescent::kSpaceHubIdKey, "of-the-old-one");
      noted.Set(crescent::kSpaceStandInKey, true);
      noted.Set(crescent::kSpaceStandInPinsKey, base::ListValue().Append("pin"));
      base::DictValue empty_registry, no_folders;
      const auto plain = crescent::AdoptSpace(empty_registry, no_folders, noted, base::ListValue());
      CHECK(plain);
      const auto& record = empty_registry.FindList("spaces")->front().GetDict();
      CHECK(!record.contains(crescent::kSpaceHubIdKey) && !record.contains(crescent::kSpaceStandInKey) && !record.contains(crescent::kSpaceStandInPinsKey));
    }
    // Adopting the same Space again: new ids again, same shape.
    const auto again = crescent::AdoptSpace(target_registry, target_folders,
        (*m_registry.FindList("spaces"))[1].GetDict(), crescent::SpaceFolders(m_folders, m_work));
    CHECK(again && again->space_id != adopted->space_id && again->folder_ids.at(m_top) != adopted->folder_ids.at(m_top));
    CHECK(*crescent::FindSidebarFolder(target_folders, again->folder_ids.at(m_inner))->FindString("parent_id") ==
          again->folder_ids.at(m_top));
    CHECK(crescent::IsValidSidebarFolders(target_folders, target_registry));

    // A Profile that never had a folder has no list of them: staging the folders of a move or an export must not need one (it crashed).
    {
      const base::DictValue none;
      CHECK(crescent::FoldersWithOriginalsOf(none, none, m_work).empty());
      CHECK(crescent::FoldersWithOriginalsOf(m_folders, none, m_work) == m_folders);
      const auto staged = crescent::FoldersWithOriginalsOf(none, m_folders, m_work);
      CHECK(staged.empty());
      auto made = m_folders.Clone();
      CHECK(crescent::FoldersWithOriginalsOf(made, m_folders, m_work).FindList("folders")->size() > made.FindList("folders")->size());
    }
    // The Hub's id of a Space a link bound is kept in the Space's own record (ids.json lost must not double it): set once, the registry stays valid, and only that Space has it.
    {
      auto bound = m_registry.Clone();
      CHECK(crescent::SetSpaceHubId(bound, m_work, "hub-work") && !crescent::SetSpaceHubId(bound, m_work, "hub-work") && !crescent::SetSpaceHubId(bound, "missing", "x"));
      CHECK(crescent::IsValidWorkspaceRegistry(bound));
      size_t with_key = 0;
      for (const auto& value : *bound.FindList("spaces")) with_key += value.GetDict().FindString(crescent::kSpaceHubIdKey) ? 1 : 0;
      CHECK_EQ(with_key, 1u);
    }
    // Export Work into a folder of Home: Work's m_folders nest under it.
    auto export_registry = m_registry.Clone();
    auto export_folders = m_folders.Clone();
    const auto exported = crescent::ExportSpaceIntoFolder(export_registry, export_folders, m_work, m_home);
    CHECK(exported);
    CHECK(!crescent::HasSpaceID(export_registry, m_work));
    CHECK(*crescent::FindSidebarFolder(export_folders, exported->folder)->FindString("name") == "Work");
    // Finding 10: the folders are made again under NEW ids (a folder cannot change Space under its id for another computer): the old ids are gone, the new ones nest as the old ones did.
    CHECK(exported->renamed.size() == 2 && exported->renamed.contains(m_top) && exported->renamed.contains(m_inner));
    CHECK(!crescent::FindSidebarFolder(export_folders, m_top) && !crescent::FindSidebarFolder(export_folders, m_inner));
    const std::string exp_top = exported->renamed.at(m_top), exp_inner = exported->renamed.at(m_inner);
    CHECK(exp_top != m_top && exp_inner != m_inner);
    CHECK(*crescent::FindSidebarFolder(export_folders, exp_top)->FindString("parent_id") == exported->folder);
    CHECK(*crescent::FindSidebarFolder(export_folders, exp_inner)->FindString("space_id") == m_home);
    CHECK(*crescent::FindSidebarFolder(export_folders, exp_inner)->FindString("parent_id") == exp_top);
    CHECK(crescent::IsValidSidebarFolders(export_folders, export_registry));
    CHECK(!crescent::ExportSpaceIntoFolder(export_registry, export_folders, m_home, m_home));
    // A draft (a Space the Create a Space panel is still making) is no destination: not of an export, a move of folders, or a move of tabs; and removing the last real Space is
    // refused while only a draft would be left (the draft cannot be removed or finished by anyone but the panel).
    {
      auto with_draft = m_registry.Clone();
      const auto draft = crescent::CreateSpace(with_draft, u"New Space");
      CHECK(draft);
      for (auto& value : *with_draft.FindList("spaces"))
        if (*value.GetDict().FindString("id") == *draft) value.GetDict().Set(crescent::kSpaceDraftKey, true);
      CHECK(crescent::IsDraftSpaceId(with_draft, *draft) && !crescent::HasRealSpaceID(with_draft, *draft) && crescent::HasRealSpaceID(with_draft, m_home));
      CHECK_EQ(crescent::RealSpaceCount(with_draft), 2u);
      auto into_draft_folders = m_folders.Clone();
      auto into_draft = with_draft.Clone();
      CHECK(!crescent::ExportSpaceIntoFolder(into_draft, into_draft_folders, m_work, *draft));
      CHECK(!crescent::MoveSpaceFoldersInto(into_draft, into_draft_folders, m_work, *draft));
      CHECK(into_draft == with_draft && into_draft_folders == m_folders);  // nothing was changed
      CHECK(!crescent::IsValidSpaceMove(with_draft, {m_work}, *draft));
      CHECK(crescent::IsValidSpaceMove(with_draft, {m_work}, m_home));
      CHECK_EQ(crescent::MainSpaceExcept(with_draft, m_home), m_work);
      CHECK_EQ(crescent::MainSpaceExcept(with_draft, m_work), m_home);
      // Exporting Work into Home leaves Home: still fine. Removing both real Spaces' last one would leave only the draft: refused.
      auto removing = with_draft.Clone();
      auto removing_folders = m_folders.Clone();
      CHECK(crescent::RemoveSpace(removing, removing_folders, m_work));
      CHECK(!crescent::RemoveSpace(removing, removing_folders, m_home));
      CHECK(crescent::RemoveSpace(removing, removing_folders, *draft));  // a draft itself is removed (Cancel) while a real Space stays
      CHECK_EQ(crescent::MainSpaceExcept(removing, "gone"), m_home);
    }

    // Delete Space with Move: Work's folders go to Home (names, nesting, order, state kept), each under a NEW id, then Work is
    // removed. A folder cannot change Space under its id for another computer or a phone (the sync contract keeps a folder in its
    // Space), so the move is a new folder in Home and the old one gone.
    {
      auto move_registry = m_registry.Clone();
      auto move_folders = m_folders.Clone();
      const auto reided = crescent::MoveSpaceFoldersInto(move_registry, move_folders, m_work, m_home);
      CHECK(reided);
      CHECK(!crescent::HasSpaceID(move_registry, m_work));
      CHECK(reided->size() == 2 && reided->contains(m_top) && reided->contains(m_inner));
      const std::string new_top = reided->at(m_top), new_inner = reided->at(m_inner);
      CHECK(new_top != m_top && new_inner != m_inner && new_top != new_inner);
      CHECK(!crescent::FindSidebarFolder(move_folders, m_top) && !crescent::FindSidebarFolder(move_folders, m_inner));  // the old ids are gone
      CHECK(*crescent::FindSidebarFolder(move_folders, new_top)->FindString("space_id") == m_home);
      CHECK(*crescent::FindSidebarFolder(move_folders, new_top)->FindString("parent_id") == "");  // still at the top level
      CHECK(*crescent::FindSidebarFolder(move_folders, new_inner)->FindString("space_id") == m_home);
      CHECK(*crescent::FindSidebarFolder(move_folders, new_inner)->FindString("parent_id") == new_top);  // nesting kept, under the new id
      CHECK(*crescent::FindSidebarFolder(move_folders, new_top)->FindString("name") == "Top");
      CHECK(crescent::IsValidSidebarFolders(move_folders, move_registry));
      // The folders of the Space that stays are not touched.
      for (const auto& value : *m_folders.FindList("folders")) {
        const auto& old_record = value.GetDict();
        if (*old_record.FindString("space_id") == m_work) continue;
        const auto* new_record = crescent::FindSidebarFolder(move_folders, *old_record.FindString("id"));
        CHECK(new_record && *new_record == old_record);
      }
      // Refused: onto itself, from or to an unknown Space, and the last Space.
      auto refused_registry = m_registry.Clone();
      auto refused_folders = m_folders.Clone();
      CHECK(!crescent::MoveSpaceFoldersInto(refused_registry, refused_folders, m_work, m_work));
      CHECK(!crescent::MoveSpaceFoldersInto(refused_registry, refused_folders, "missing", m_home));
      CHECK(!crescent::MoveSpaceFoldersInto(refused_registry, refused_folders, m_work, "missing"));
      CHECK(refused_folders == m_folders && refused_registry == m_registry);  // nothing changed
    }

    // Delete: m_folders go with the Space; the last Space stays unless replaced.
    auto delete_registry = m_registry.Clone();
    auto delete_folders = m_folders.Clone();
    CHECK(crescent::RemoveSpace(delete_registry, delete_folders, m_work));
    CHECK(!crescent::FindSidebarFolder(delete_folders, m_top) && crescent::FindSidebarFolder(delete_folders, m_other));
    CHECK(!crescent::RemoveSpace(delete_registry, delete_folders, m_home));
    CHECK(crescent::RemoveSpace(delete_registry, delete_folders, m_home, /*allow_last=*/true));
    CHECK(delete_registry.FindList("spaces")->size() == 1 && !crescent::HasSpaceID(delete_registry, m_home));
    CHECK(crescent::IsValidSidebarFolders(delete_folders, delete_registry));
    // The last Space of a Profile deleted while another Profile keeps its own (owner decision 2026-12-13, as Arc): the Profile is kept with no Spaces. Its registry is the empty dictionary,
    // which is valid everywhere (a Profile with no Space yet has it), its Space and the Space's folders are gone, no new Home is made, and a Space can be put in it again.
    {
      auto last_registry = m_registry.Clone();
      auto last_folders = m_folders.Clone();
      CHECK(!crescent::RemoveLastSpace(last_registry, last_folders, m_work));  // two Spaces: not the last
      CHECK(last_registry == m_registry && last_folders == m_folders);
      CHECK(crescent::RemoveSpace(last_registry, last_folders, m_work));
      CHECK(!crescent::RemoveLastSpace(last_registry, last_folders, "missing") && last_registry.FindList("spaces")->size() == 1);  // not a Space of the Profile
      CHECK(crescent::RemoveLastSpace(last_registry, last_folders, m_home));
      CHECK(last_registry.empty() && last_folders.empty());
      CHECK(crescent::IsValidWorkspaceRegistry(last_registry) && crescent::IsValidSidebarFolders(last_folders, last_registry));
      CHECK(!crescent::HasSpaceID(last_registry, m_home) && crescent::ResolveSpaceID(last_registry, m_home).empty() && crescent::MainSpaceExcept(last_registry, m_home).empty());
      CHECK(!crescent::RemoveLastSpace(last_registry, last_folders, m_home));  // nothing left to remove
      // Settings counts none ("Not used"); a Space moved in later starts the Profile's list again, without a made-up Home beside it.
      const auto back_record = crescent::NewSpaceRecord(u"Back");
      const auto back = crescent::AdoptSpace(last_registry, last_folders, back_record, base::ListValue());
      CHECK(back && last_registry.FindList("spaces")->size() == 1 && crescent::HasSpaceID(last_registry, back->space_id));
      CHECK(*last_registry.FindList("spaces")->front().GetDict().FindString("name") == "Back");
      // A Space with nothing in its Profile's list can also be made from the Create a Space panel (the registry is empty: CreateSpace starts it with Home, as for any new Profile).
      base::DictValue fresh;
      CHECK(crescent::CreateSpace(fresh, u"Work") && fresh.FindList("spaces")->size() == 2);
    }
    // Delete Folder: a folder goes with its subfolders; siblings stay.
    auto folder_delete = m_folders.Clone();
    const auto m_deep = *crescent::CreateSidebarFolder(folder_delete, m_registry, m_work, u"Deep");
    CHECK(crescent::MoveSidebarFolder(folder_delete, m_registry, m_deep, m_inner));
    const auto gone = crescent::DeleteSidebarFolder(folder_delete, m_registry, m_top);
    CHECK(gone && gone->size() == 3 && gone->contains(m_deep) && gone->contains(m_inner));
    CHECK(!crescent::FindSidebarFolder(folder_delete, m_deep) && crescent::FindSidebarFolder(folder_delete, m_other));
    CHECK(crescent::IsValidSidebarFolders(folder_delete, m_registry));
    CHECK(!crescent::DeleteSidebarFolder(folder_delete, m_registry, m_top));
    auto inner_only = m_folders.Clone();
    const auto inner_gone = crescent::DeleteSidebarFolder(inner_only, m_registry, m_inner);
    CHECK(inner_gone && inner_gone->size() == 1 && crescent::FindSidebarFolder(inner_only, m_top));
    // A Space's own look round-trips through its record and moves with it.
    crescent::ThemeSettings m_look;
    m_look.theme = crescent::Theme::kLumen;
    m_look.chosen_grain = 70;
    m_look.chosen_glow = 20;
    m_look.chosen_texture = crescent::SidebarTexture::kRipples;
    m_look.chosen_scheme = crescent::ThemeScheme::kDark;
    CHECK(crescent::SetSpaceLook(m_registry, m_work, crescent::SpaceLookDict(m_look)));
    const auto& m_work_record = (*m_registry.FindList("spaces"))[1].GetDict();
    const auto m_read = crescent::SpaceLookSettings(m_work_record, crescent::AppearanceMode::kMono);
    CHECK(m_read && m_read->theme == crescent::ThemeRef(crescent::Theme::kLumen) && m_read->grain() == 70 && m_read->glow() == 20);
    CHECK(m_read->texture() == crescent::SidebarTexture::kRipples && m_read->space_look);
    CHECK(m_read->prism_mode == crescent::AppearanceMode::kMono);
    CHECK(crescent::ResolveTheme(*m_read, false).texture == crescent::SidebarTexture::kRipples);
    CHECK(crescent::ResolveTheme(*m_read, false).grain_alpha > 0);  // Grain in every theme.
    CHECK(!crescent::SpaceLookSettings((*m_registry.FindList("spaces"))[0].GetDict(), crescent::AppearanceMode::kMono));
    base::DictValue m_bad;
    m_bad.Set("grain", 3);
    CHECK(!crescent::SetSpaceLook(m_registry, m_work, m_bad));
    CHECK(crescent::SetSpaceLook(m_registry, m_work, base::DictValue()));
    CHECK(!(*m_registry.FindList("spaces"))[1].GetDict().FindDict("look"));
    std::cout << "SPACE_MENU_COLOR_DELETE_EXPORT_ADOPT_PASS\nSPACE_LOOK_ROUND_TRIP_PASS\nFOLDER_DELETE_SUBTREE_PASS\n";
  }
  {
    // The order of Spaces (a drag in the footer): only the order changes. A,
    // B (a draft the person is still making), C, D.
    base::DictValue ordered;
    CHECK(crescent::InitializeWorkspaceRegistry(ordered));
    CHECK(crescent::CreateSpace(ordered, u"Draft"));
    CHECK(crescent::CreateSpace(ordered, u"Work"));
    CHECK(crescent::CreateSpace(ordered, u"Reading 📚"));
    ordered.Set("unknown", "kept");
    auto* list = ordered.FindList("spaces");
    (*list)[1].GetDict().Set("draft", true);
    (*list)[2].GetDict().Set("color", "#112233");
    (*list)[2].GetDict().Set("later_field", base::DictValue().Set("n", 1));
    std::vector<std::string> ids, bytes;
    for (const auto& value : *list) {
      ids.push_back(*value.GetDict().FindString("id"));
      bytes.push_back(*base::WriteJson(value));
    }
    const auto saved = ordered.Clone();
    // Which of A, B, C, D is where, each record as it was byte for byte.
    const auto order = [&](const base::DictValue& data) {
      std::string out;
      const std::string names = "ABCD";
      for (const auto& value : *data.FindList("spaces")) {
        const auto json = *base::WriteJson(value);
        for (size_t i = 0; i < bytes.size(); ++i)
          if (json == bytes[i]) out += names[i];
      }
      return out;
    };
    const auto moved = [&](size_t which, size_t place) {
      auto data = saved.Clone();
      CHECK(crescent::MoveSpaceTo(data, ids[which], place));
      CHECK(crescent::IsValidWorkspaceRegistry(data));
      CHECK_EQ(data.FindList("spaces")->size(), 4u);
      CHECK(*data.FindString("unknown") == "kept" && data.FindInt("version") == 1);
      return order(data);
    };
    CHECK_EQ(order(saved), "ABCD");
    CHECK_EQ(moved(2, 0), "CABD");  // To the front.
    CHECK_EQ(moved(0, 3), "BCDA");  // To the back.
    CHECK_EQ(moved(3, 1), "ADBC");
    CHECK_EQ(moved(0, 1), "BACD");
    CHECK_EQ(moved(1, 3), "ACDB");  // A draft moves like any other.
    CHECK_EQ(moved(2, 2), "ABCD");  // Where it is.
    auto same = saved.Clone();
    CHECK(crescent::MoveSpaceTo(same, ids[2], 2) && same == saved);
    // Refused, and nothing changes: an unknown Space, a place past the end, no
    // registry, a registry that is not one.
    auto refused = saved.Clone();
    CHECK(!crescent::MoveSpaceTo(refused, "missing", 0));
    CHECK(!crescent::MoveSpaceTo(refused, "", 0));
    CHECK(!crescent::MoveSpaceTo(refused, base::Uuid::GenerateRandomV4().AsLowercaseString(), 0));
    CHECK(!crescent::MoveSpaceTo(refused, ids[0], 4));
    CHECK(refused == saved);
    base::DictValue none;
    CHECK(!crescent::MoveSpaceTo(none, ids[0], 0) && none.empty());
    auto newer = saved.Clone();
    newer.Set("version", 2);
    const auto untouched = newer.Clone();
    CHECK(!crescent::MoveSpaceTo(newer, ids[2], 0) && newer == untouched);
    // The first Space is the main one: it follows the order.
    auto reordered = saved.Clone();
    CHECK(crescent::MoveSpaceTo(reordered, ids[2], 0));
    CHECK(crescent::MainSpaceExcept(reordered, ids[0]) == ids[2]);
    std::cout << "SPACE_ORDER_MOVE_PASS\n";
  }
  {
    // Move to Profile through the production functions: the adoption (AdoptSpaceInRow) puts the Space where the row showed it, and when the
    // move has succeeded FinishMoveRow keeps its place in the saved row. (Crash recovery is the browser's own and is not covered here.)
    using crescent::SpaceRowItem;
    const auto mv_make = [](const std::string& mv_id, const std::string& mv_name) {
      base::DictValue mv_record;
      mv_record.Set("id", mv_id);
      mv_record.Set("name", mv_name);
      return mv_record;
    };
    const std::string mv_a_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    const std::string mv_b_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    const std::string mv_c_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    const std::string mv_x_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    const std::string mv_z_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    const auto mv_registry_of = [&](const std::vector<std::pair<std::string, std::string>>& mv_records) {
      base::DictValue mv_registry;
      mv_registry.Set("version", 1);
      base::ListValue mv_list;
      for (const auto& [mv_id, mv_name] : mv_records) mv_list.Append(mv_make(mv_id, mv_name));
      mv_registry.Set("spaces", std::move(mv_list));
      return mv_registry;
    };
    const auto mv_row_text = [](const std::vector<SpaceRowItem>& mv_row) {
      std::string mv_out;
      for (const auto& mv_item : mv_row) mv_out += (mv_out.empty() ? "" : " ") + crescent::SpaceRowKey(mv_item);
      return mv_out;
    };
    const auto mv_ids_of = [](const base::DictValue& mv_reg) {
      std::vector<std::string> mv_out;
      for (const auto& mv_value : *mv_reg.FindList("spaces")) mv_out.push_back(*mv_value.GetDict().FindString("id"));
      return mv_out;
    };
    const auto mv_a_record = mv_make(mv_a_id, "a");
    // Saved `B, X/x, A/a, A/z`, B holds b and c: the row shows B/b B/c X/x A/a A/z, and a goes into B.
    auto mv_b_registry = mv_registry_of({{mv_b_id, "b"}, {mv_c_id, "c"}});
    const std::vector<std::string> mv_saved = {"B", "X/" + mv_x_id, "A/" + mv_a_id, "A/" + mv_z_id};
    const std::vector<crescent::SpaceRowProfile> mv_pre = {{"A", {mv_a_id, mv_z_id}, false}, {"B", {mv_b_id, mv_c_id}, false}, {"X", {mv_x_id}, false}};
    const auto mv_shown = crescent::BuildSpaceRow(mv_pre, mv_saved);
    CHECK(mv_row_text(mv_shown) == "B/" + mv_b_id + " B/" + mv_c_id + " X/" + mv_x_id + " A/" + mv_a_id + " A/" + mv_z_id);
    base::DictValue mv_folders;
    const auto mv_adopted = crescent::AdoptSpaceInRow(mv_b_registry, mv_folders, mv_a_record, base::ListValue(), mv_shown, {"A", mv_a_id}, "B");
    CHECK(mv_adopted && mv_ids_of(mv_b_registry)[2] == mv_adopted->space_id);  // after c: its place in B
    const auto mv_pre_row = crescent::PreMoveRow(mv_pre, mv_saved, {"A", mv_a_id});
    CHECK(mv_pre_row);
    const std::vector<crescent::SpaceRowProfile> mv_final = {{"A", {mv_z_id}, false}, {"B", mv_ids_of(mv_b_registry), false}, {"X", {mv_x_id}, false}};
    const std::string mv_expected = "B/" + mv_b_id + " B/" + mv_c_id + " X/" + mv_x_id + " B/" + mv_adopted->space_id + " A/" + mv_z_id;
    const std::string mv_new_key = "B/" + mv_adopted->space_id;
    // The success step, as the browser takes it: the new key takes the old key's place, nothing else moves.
    const auto mv_done = crescent::FinishMoveRow(mv_saved, *mv_pre_row, mv_saved, "A/" + mv_a_id, mv_new_key, "B", mv_ids_of(mv_b_registry));
    CHECK(mv_row_text(crescent::BuildSpaceRow(mv_final, mv_done)) == mv_expected);
    // A drag made while the move ran is kept.
    const std::vector<std::string> mv_dragged = {"B", "A/" + mv_a_id, "X/" + mv_x_id, "A/" + mv_z_id};
    const std::vector<crescent::SpaceRowProfile> mv_dragged_final = mv_final;
    CHECK(mv_row_text(crescent::BuildSpaceRow(mv_dragged_final, crescent::FinishMoveRow(mv_saved, *mv_pre_row, mv_dragged, "A/" + mv_a_id, mv_new_key, "B", mv_ids_of(mv_b_registry)))) ==
          "B/" + mv_b_id + " B/" + mv_c_id + " B/" + mv_adopted->space_id + " X/" + mv_x_id + " A/" + mv_z_id);
    // An empty pref is the natural order: nothing is captured, nothing is saved.
    CHECK(!crescent::PreMoveRow(mv_pre, {}, {"A", mv_a_id}));
    // Not placed when the Space is not in the row: appended.
    CHECK(crescent::AdoptedSpacePlace(mv_shown, {"Q", "q"}, "B", 2) == 2u);
    // A registry that is not one is unreadable (the row is then not touched); an empty one is valid.
    base::DictValue mv_empty_list;
    mv_empty_list.Set("version", 1);
    mv_empty_list.Set("spaces", base::ListValue());
    CHECK(!crescent::ReadSpaceIdList(mv_empty_list));
    CHECK(crescent::ReadSpaceIdList(base::DictValue()) && crescent::ReadSpaceIdList(base::DictValue())->empty());
    CHECK(crescent::ReadSpaceIdList(mv_b_registry) && crescent::ReadSpaceIdList(mv_b_registry)->size() == 3u);
    // Neither copy of a Space that is moving can be lifted (the browser's own journal entries are read as they are).
    {
      base::ListValue mv_pending;
      mv_pending.Append(base::DictValue().Set("source", "A").Set("target", "B").Set("space", mv_a_id).Set("adopted", mv_adopted->space_id));
      mv_pending.Append("not an entry");
      CHECK(crescent::SpaceIsMoving(mv_pending, "A", mv_a_id));
      CHECK(crescent::SpaceIsMoving(mv_pending, "B", mv_adopted->space_id));
      CHECK(!crescent::SpaceIsMoving(mv_pending, "A", mv_z_id) && !crescent::SpaceIsMoving(mv_pending, "B", mv_b_id));
      CHECK(!crescent::SpaceIsMoving(base::ListValue(), "A", mv_a_id));
      base::ListValue mv_old_build;
      mv_old_build.Append(base::DictValue().Set("source", "A").Set("target", "B").Set("space", mv_a_id));
      CHECK(crescent::SpaceIsMoving(mv_old_build, "B", mv_a_id));
      base::ListValue mv_malformed;
      mv_malformed.Append(base::DictValue().Set("source", "A").Set("target", "B").Set("space", mv_a_id).Set("adopted", 5));
      CHECK(!crescent::SpaceIsMoving(mv_malformed, "A", mv_a_id));
    }
    std::cout << "SPACE_MOVE_ROW_PASS\n";
  }
}
