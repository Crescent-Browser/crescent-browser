// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <initializer_list>
#include <map>
#include <memory>
#include "base/functional/callback.h"
#include "components/prefs/pref_change_registrar.h"

namespace crescent {
// The owner must Remove a source before its PrefService is destroyed. Keeping
// registrars separate lets a settings panel track several loaded Profiles
// without loading any additional Profile or extending its lifetime.
class SettingsPrefObservations {
 public:
  SettingsPrefObservations();
  ~SettingsPrefObservations();
  void Observe(PrefService* prefs, std::initializer_list<const char*> keys,
               base::RepeatingClosure changed) {
    auto& registrar = registrars_[prefs];
    if (!registrar) {
      registrar = std::make_unique<PrefChangeRegistrar>();
      registrar->Init(prefs);
    }
    for (const auto* key : keys) {
      if (!registrar->IsObserved(key)) registrar->Add(key, changed);
    }
  }
  void Remove(PrefService* prefs) { registrars_.erase(prefs); }
  void Clear() { registrars_.clear(); }
 private:
  std::map<PrefService*, std::unique_ptr<PrefChangeRegistrar>> registrars_;
};
}  // namespace crescent
