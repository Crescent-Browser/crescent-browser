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
  Apply();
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
  arrived_.clear();
  subscribers_.Notify();
}

base::CallbackListSubscription MenuFileEntries::Subscribe(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return subscribers_.Add(std::move(callback));
}

void MenuFileEntries::OnConfigFileChanged(const std::string& file, const config::Value&, const config::FileStatus&) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // commands.jsonc too: an entry that starts a program from now on may be one that a node from another computer names.
  if ((file != config::kMenusFileName && file != config::kCommandsFileName) || !service_) return;
  // The service resolved the file once, on its own sequence, before it told anyone. A file that does not parse keeps its last good menus (the service's value is that);
  // an edit that changes nothing tells nobody.
  Apply();
}

void MenuFileEntries::Apply() {
  const config::MenusResolved* const resolved = service_->menus_resolved();
  if (!resolved) return;
  config::MenusResolved in_use = MenusInUse(*resolved, service_->arrived_menu_nodes(), Commands());
  if (in_use == resolved_ && service_->arrived_menu_nodes() == arrived_) return;
  resolved_ = std::move(in_use);
  arrived_ = service_->arrived_menu_nodes();
  subscribers_.Notify();
}

std::span<const config::CommandEntry> MenuFileEntries::Commands() const {
  const config::CommandsResolved* const commands = service_ ? service_->commands_resolved() : nullptr;
  return commands ? std::span<const config::CommandEntry>(commands->entries) : std::span<const config::CommandEntry>();
}

bool MenuFileEntries::MayRun(std::string_view id) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const config::MenuNode* const node = resolved_.Find(id);
  return node && !MenuNodeHeldBack(*node, arrived_, Commands());
}

}  // namespace crescent
