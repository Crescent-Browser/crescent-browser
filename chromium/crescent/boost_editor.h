// Copyright 2026 Crescent Authors. MIT License.
// A Boost's editor (docs/implementation-status.md, "Boosts"): the Boost's site in a card over the window's page (a Peek, crescent/peek.h) and, beside the card, a panel with the
// colour, fonts, size, case, zap and code controls. Every change shows at once on the card's page and on every open page of that host in the Profile, and is saved. Compiled
// with the browser view.
#pragma once

#include <string>

class BrowserWindowInterface;

namespace crescent {

// Opens the editor for Boost `id` of the window's Profile. False, doing nothing, when there is no such Boost or the window cannot show a Peek.
bool OpenBoostEditor(BrowserWindowInterface* browser, const std::string& id);

}  // namespace crescent
