// Copyright 2026 Crescent Authors. MIT License.
// menus.toml in the command bar: the special members that Chromium's style check wants out of line (see menu_bar.h).
#include "crescent/menu_bar.h"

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

}  // namespace crescent
