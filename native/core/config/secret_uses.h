// Copyright 2026 Crescent Authors. MIT License.
// Where each secret is used, for Settings > Advanced > Secrets: the entries of the config files that name it. Names only; no value comes near this.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <span>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/live_folders_map.h"
#include "native/core/config/pages_map.h"

namespace crescent::config {

// One entry that names one secret: `by` is what a person calls the entry ("the widget Build status", "the page Morning").
struct SecretUse {
  std::string name;
  std::string by;
  bool operator==(const SecretUse&) const = default;
};

void AddCommandSecretUses(const CommandsResolved& commands, std::vector<SecretUse>* uses);
void AddLiveFolderSecretUses(const LiveFoldersResolved& folders, std::vector<SecretUse>* uses);
void AddLayoutSecretUses(const LayoutResolved& layout, std::vector<SecretUse>* uses);
void AddPageSecretUses(const PageFile& page, std::vector<SecretUse>* uses);

struct SecretRow {
  std::string name;
  bool set = false;
  std::vector<std::string> used_by;  // each once, in the order of `uses`
  bool operator==(const SecretRow&) const = default;
};

// One row for each secret that is set and each name a file asks for, in byte order of the names.
std::vector<SecretRow> SecretRows(std::span<const std::string> set, std::span<const SecretUse> uses);

// "Used by the widget Build status and the page Morning"; at most three, then "and 2 more"; "Not used by a config file" with none.
std::string SecretUsedByText(const SecretRow& row);

}  // namespace crescent::config
