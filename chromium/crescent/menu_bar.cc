// Copyright 2026 Crescent Authors. MIT License.
// menus.toml in the command bar: the special members that Chromium's style check wants out of line (see menu_bar.h),
// and what came from another computer.
#include "crescent/menu_bar.h"

#include "base/strings/string_number_conversions.h"
#include <native/core/config/program_check.h>
#include <native/core/config/secret_scan.h>

namespace crescent {

MenuRowFacts::MenuRowFacts() = default;
MenuRowFacts::MenuRowFacts(const MenuRowFacts&) = default;
MenuRowFacts::MenuRowFacts(MenuRowFacts&&) noexcept = default;
MenuRowFacts& MenuRowFacts::operator=(const MenuRowFacts&) = default;
MenuRowFacts& MenuRowFacts::operator=(MenuRowFacts&&) noexcept = default;
MenuRowFacts::~MenuRowFacts() = default;

MenuListedRow::MenuListedRow() = default;
MenuListedRow::MenuListedRow(const MenuListedRow&) = default;
MenuListedRow::MenuListedRow(MenuListedRow&&) noexcept = default;
MenuListedRow& MenuListedRow::operator=(const MenuListedRow&) = default;
MenuListedRow& MenuListedRow::operator=(MenuListedRow&&) noexcept = default;
MenuListedRow::~MenuListedRow() = default;

MenuGroupPath::MenuGroupPath() = default;
MenuGroupPath::MenuGroupPath(const MenuGroupPath&) = default;
MenuGroupPath::MenuGroupPath(MenuGroupPath&&) noexcept = default;
MenuGroupPath& MenuGroupPath::operator=(const MenuGroupPath&) = default;
MenuGroupPath& MenuGroupPath::operator=(MenuGroupPath&&) noexcept = default;
MenuGroupPath::~MenuGroupPath() = default;

bool MenuNodeHeldBack(const config::MenuNode& node, const std::set<std::string>& arrived, std::span<const config::CommandEntry> entries) {
  return arrived.contains(node.id) && config::MayStartProgram(config::CheckMenuNode(node, entries));
}

config::MenusResolved MenusInUse(const config::MenusResolved& menus, const std::set<std::string>& arrived, std::span<const config::CommandEntry> entries) {
  config::MenusResolved in_use = menus;
  std::erase_if(in_use.nodes, [&](const config::MenuNode& node) { return node.kind == config::MenuNodeKind::kOverride && MenuNodeHeldBack(node, arrived, entries); });
  return in_use;
}

std::string ArrivedOverridesText(const config::MenusResolved& menus, const std::set<std::string>& arrived) {
  constexpr size_t kNamed = 10;
  std::string text;
  size_t count = 0;
  for (const config::MenuNode& node : menus.nodes) {
    if (node.kind != config::MenuNodeKind::kOverride || !arrived.contains(node.id) || (node.title.empty() && !node.hidden && node.aliases.empty())) continue;
    if (++count > kNamed) continue;
    text += text.empty() ? "From your other computers: " : "; ";
    text += config::IdWithoutSecret(node.id);
    if (!node.title.empty()) text += " is called \u201c" + node.title + "\u201d";
    if (node.hidden) text += node.title.empty() ? " is hidden from the command bar" : " and is hidden from the command bar";
    if (node.title.empty() && !node.hidden) text += " has other aliases";
  }
  if (count > kNamed) text += "; and " + base::NumberToString(count - kNamed) + " more";
  return text.empty() ? text : text + ". Change this in menus.toml.";
}

}  // namespace crescent
