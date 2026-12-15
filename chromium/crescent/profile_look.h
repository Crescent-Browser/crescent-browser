// Copyright 2026 Crescent Authors. MIT License.
// A Profile's theme under the colour controls of Settings (issue #281): what the controls show, when it is written to the Profile's prefs, and the colour bubble's
// Undo. No views, so settings_actions_smoke tests it; the views are in space_theme_editor.cc.
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include "base/auto_reset.h"
#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "crescent/look_history.h"
#include "crescent/theme_choices.h"
#include "crescent/themes.h"

namespace crescent {

// A change shows on the control at once and is written to the Profile soon after, so a drag writes a few times a second and every window follows it. A change made
// elsewhere is taken up. `changed` runs whenever settings() may be different.
class ProfileLookDraft {
 public:
  static constexpr base::TimeDelta kWriteDelay = base::Milliseconds(100);

  ProfileLookDraft(PrefService* prefs, base::RepeatingClosure changed);
  ~ProfileLookDraft();
  ProfileLookDraft(const ProfileLookDraft&) = delete;
  ProfileLookDraft& operator=(const ProfileLookDraft&) = delete;

  const ThemeSettings& settings() const { return settings_; }
  // Whether it still observes the Profile's prefs.
  bool following() const { return !registrar_.IsEmpty(); }

  // Picked colours. Rules that take none (Prism) become Afterglow as the Profile has it.
  void SetColors(PrismColor first, std::optional<PrismColor> second, std::optional<PrismColor> third,
                 LookSource source = LookSource::kOther) {
    if (!prefs_) return;
    Set(WithColours(Base(), first, second, third), source);
  }
  // One, two or three colours (ProfileColoursForCount).
  void SetColourCount(int count) {
    if (prefs_) Set(ProfileColoursForCount(prefs_, settings_, count), LookSource::kOther);
  }
  void Shuffle(uint64_t seed) {
    if (prefs_) Set(ShuffledProfileLook(Base(), seed), LookSource::kOther);
  }
  void SetGlow(int value) {
    ThemeSettings next = settings_;
    next.SetGlow(std::clamp(value, 0, 100));
    Set(std::move(next), LookSource::kGlow);
  }
  void SetGrain(int value) {
    ThemeSettings next = settings_;
    next.SetGrain(std::clamp(value, 0, 100));
    Set(std::move(next), LookSource::kGrain);
  }
  // The Custom card: where the theme's rules take no picked colours, the Profile moves to Afterglow, at once.
  void MoveToPickedRules() {
    if (!prefs_ || !ThemePrefsWritable(prefs_) || RulesTakePickedColours(settings_.theme.rules)) return;
    Set(Base(), LookSource::kOther);
    Flush();
  }

  // A press on the colour field, slider or dial, until its release: one Undo step, written as it ends.
  void BeginGesture() { history_.BeginGesture(); }
  void EndGesture() {
    history_.EndGesture();
    Flush();
  }

  bool CanUndo() const { return history_.CanUndo(); }
  // Puts the Profile's stored theme back as it was before the last change made here, keys included. False when there is nothing to undo.
  bool Undo() {
    if (!prefs_) return false;
    const std::string now = Stored();
    std::optional<LookStep> step = history_.Undo();
    // A run of changes can end where it began: skip steps that change nothing.
    while (step && step->stored == now) step = history_.Undo();
    if (!step) return false;
    write_.Stop();
    unwritten_ = false;
    {
      base::AutoReset<bool> writing(&writing_, true);
      Restore(step->stored);
    }
    Reread();
    return true;
  }

  // Writes what is waiting.
  void Flush() {
    write_.Stop();
    if (!unwritten_) return;
    unwritten_ = false;
    if (!prefs_) return;
    bool written = false;
    {
      // Two prefs are written one after the other: neither is read back between them.
      base::AutoReset<bool> writing(&writing_, true);
      written = WriteThemeSettings(prefs_, settings_);
    }
    if (!written) Reread();
  }
  // Writes what is waiting and lets go of the Profile's prefs: the view is closing and may be destroyed only later, or the Profile is going away.
  void Detach() {
    Flush();
    registrar_.Reset();
    themes_ = {};
    prefs_ = nullptr;
  }

 private:
  ThemeSettings Base() const {
    return RulesTakePickedColours(settings_.theme.rules) ? settings_ : ProfileColourBase(prefs_);
  }
  void Set(ThemeSettings next, LookSource source) {
    if (!prefs_ || next == settings_) return;
    history_.Record(LookStep{settings_, false, SpaceColors(), Stored()}, source, base::TimeTicks::Now());
    written_.insert(next.theme.id);
    settings_ = std::move(next);
    unwritten_ = true;
    changed_.Run();
    if (!write_.IsRunning()) write_.Start(FROM_HERE, kWriteDelay, base::BindOnce(&ProfileLookDraft::Flush, base::Unretained(this)));
  }
  void Reread() {
    if (writing_ || unwritten_ || !prefs_) return;
    settings_ = ReadThemeSettings(prefs_);
    changed_.Run();
  }
  // The theme prefs as the Profile has them, with what is waiting to be written counted in: {"theme", "options"}, each only where the Profile has its own.
  std::string Stored() const {
    base::DictValue stored;
    if (const base::Value* theme = prefs_->GetUserPrefValue(kThemePref)) stored.Set("theme", theme->Clone());
    if (const base::Value* options = prefs_->GetUserPrefValue(kThemeOptionsPref)) stored.Set("options", options->Clone());
    if (unwritten_) {
      base::DictValue* options = stored.EnsureDict("options");
      options->Set(settings_.theme.id, ThemeSettingsMergedInto(settings_, options->FindDict(settings_.theme.id)));
      stored.Set("theme", settings_.theme.id);
    }
    return base::WriteJson(stored).value_or(std::string());
  }
  // Only the entries of the themes written here go back: another theme's, changed meanwhile, is left alone.
  void Restore(const std::string& json) {
    std::optional<base::DictValue> stored = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
    if (!stored || !ThemePrefsWritable(prefs_)) return;
    const base::DictValue* before = stored->FindDict("options");
    base::DictValue options;
    if (const base::Value* now = prefs_->GetUserPrefValue(kThemeOptionsPref); now && now->is_dict()) options = now->GetDict().Clone();
    for (const std::string& id : written_) {
      if (const base::Value* entry = before ? before->Find(id) : nullptr) options.Set(id, entry->Clone());
      else options.Remove(id);
    }
    if (!before && options.empty()) prefs_->ClearPref(kThemeOptionsPref);
    else prefs_->SetDict(kThemeOptionsPref, std::move(options));
    if (const std::string* theme = stored->FindString("theme")) prefs_->SetString(kThemePref, *theme);
    else prefs_->ClearPref(kThemePref);
  }

  raw_ptr<PrefService> prefs_;
  const base::RepeatingClosure changed_;
  ThemeSettings settings_;
  LookHistory history_;
  std::set<std::string> written_;  // the themes whose entries were written here
  bool unwritten_ = false;
  bool writing_ = false;
  base::OneShotTimer write_;
  PrefChangeRegistrar registrar_;
  base::CallbackListSubscription themes_;
};

inline ProfileLookDraft::ProfileLookDraft(PrefService* prefs, base::RepeatingClosure changed)
    : prefs_(prefs), changed_(std::move(changed)), settings_(ReadThemeSettings(prefs)) {
  registrar_.Init(prefs);
  for (const char* pref : {kThemePref, kThemeOptionsPref, kAppearanceModePref})
    if (prefs->FindPreference(pref)) registrar_.Add(pref, base::BindRepeating(&ProfileLookDraft::Reread, base::Unretained(this)));
  themes_ = SubscribeUserThemes(base::BindRepeating(&ProfileLookDraft::Reread, base::Unretained(this)));
}
inline ProfileLookDraft::~ProfileLookDraft() = default;

}  // namespace crescent
