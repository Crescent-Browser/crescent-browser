// Copyright 2026 Crescent Authors. MIT License.
// The out-of-line members of the rules in other_computers_rules.h (a class with a container member needs an explicit constructor and destructor under Chromium's style checks). Plain standard
// library only: the browser and other_computers_smoke link it through the phone_sync_collect source set.
#include "crescent/other_computers_rules.h"

namespace crescent::other_computers {

MenuTally::MenuTally() = default;
MenuTally::~MenuTally() = default;

uint64_t MenuTally::Opened() {
  open_.insert(++last_);
  return last_;
}

bool MenuTally::Closed(uint64_t token) {
  return open_.erase(token) > 0;
}

}  // namespace crescent::other_computers
