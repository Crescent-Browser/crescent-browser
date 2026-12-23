// Copyright 2026 Crescent Authors. MIT License.
// Where each secret is used: see secret_uses.h.
#include "native/core/config/secret_uses.h"

#include <algorithm>
#include <map>
#include <utility>

namespace crescent::config {

namespace {

constexpr size_t kMaxUsesInALine = 3;

void AddNames(const std::vector<std::string>& names, const std::string& by, std::vector<SecretUse>* uses) {
  for (const std::string& name : names) uses->push_back({name, by});
}

}  // namespace

void AddCommandSecretUses(const CommandsResolved& commands, std::vector<SecretUse>* uses) {
  for (const CommandEntry& entry : commands.entries) AddNames(entry.secrets, "the command " + entry.title, uses);
}

void AddLiveFolderSecretUses(const LiveFoldersResolved& folders, std::vector<SecretUse>* uses) {
  for (const LiveFolderEntry& entry : folders.entries) AddNames(entry.secrets, "the Live Folder " + entry.name, uses);
}

void AddLayoutSecretUses(const LayoutResolved& layout, std::vector<SecretUse>* uses) {
  for (const WidgetEntry& entry : layout.widgets) AddNames(entry.secrets, "the widget " + (entry.title.empty() ? entry.id : entry.title), uses);
}

void AddPageSecretUses(const PageFile& page, std::vector<SecretUse>* uses) {
  const std::string by = "the page " + page.title;
  for (const PageSection& section : page.sections) {
    if (!section.ics_secret.empty()) uses->push_back({section.ics_secret, by});
    AddNames(section.secrets, by, uses);
  }
}

std::vector<SecretRow> SecretRows(std::span<const std::string> set, std::span<const SecretUse> uses) {
  std::map<std::string, SecretRow> rows;
  const auto row_of = [&rows](const std::string& name) -> SecretRow& {
    SecretRow& row = rows[name];
    row.name = name;
    return row;
  };
  for (const std::string& name : set) row_of(name).set = true;
  for (const SecretUse& use : uses) {
    SecretRow& row = row_of(use.name);
    if (std::ranges::find(row.used_by, use.by) == row.used_by.end()) row.used_by.push_back(use.by);
  }
  std::vector<SecretRow> list;
  for (auto& [name, row] : rows) list.push_back(std::move(row));
  return list;
}

std::string SecretUsedByText(const SecretRow& row) {
  if (row.used_by.empty()) return "Not used by a config file";
  std::string text = "Used by ";
  const size_t shown = std::min(row.used_by.size(), kMaxUsesInALine);
  const size_t more = row.used_by.size() - shown;
  for (size_t i = 0; i < shown; ++i) {
    if (i > 0) text += more == 0 && i + 1 == shown ? " and " : ", ";
    text += row.used_by[i];
  }
  if (more > 0) text += " and " + std::to_string(more) + " more";
  return text;
}

}  // namespace crescent::config
