// Copyright 2026 Crescent Authors. MIT License.
// menus.toml in the browser: see menu_file_entries.h.
#include "crescent/menu_file_entries.h"

#include <utility>

namespace crescent {

// static
MenuFileEntries& MenuFileEntries::Get() {
  static base::NoDestructor<MenuFileEntries> instance;
  return *instance;
}

MenuFileEntries::MenuFileEntries() = default;
MenuFileEntries::~MenuFileEntries() = default;

void MenuFileEntries::Attach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_ == service) return;
  if (service_) service_->RemoveObserver(this);
  service_ = service;
  if (!service) return;
  service->AddObserver(this);
  if (const config::MenusResolved* resolved = service->menus_resolved()) {
    if (Apply(*resolved)) subscribers_.Notify();
  }
}

void MenuFileEntries::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service || service_ != service) return;
  service_->RemoveObserver(this);
  service_ = nullptr;
}

void MenuFileEntries::ResetForTesting() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_) service_->RemoveObserver(this);
  service_ = nullptr;
  resolved_ = config::MenusResolved();
  subscribers_.Notify();
}

base::CallbackListSubscription MenuFileEntries::Subscribe(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return subscribers_.Add(std::move(callback));
}

void MenuFileEntries::OnConfigFileChanged(const std::string& file, const config::Value&, const config::FileStatus&) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (file != config::kMenusFileName || !service_) return;
  // The service resolved the file once, on its own sequence, before it told anyone. A file that does not parse keeps its last good menus (the service's value is that);
  // an edit that changes nothing tells nobody.
  if (const config::MenusResolved* resolved = service_->menus_resolved()) {
    if (Apply(*resolved)) subscribers_.Notify();
  }
}

bool MenuFileEntries::Apply(const config::MenusResolved& resolved) {
  if (resolved == resolved_) return false;
  resolved_ = resolved;
  return true;
}

}  // namespace crescent
