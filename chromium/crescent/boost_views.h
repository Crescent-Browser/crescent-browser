// Copyright 2026 Crescent Authors. MIT License.
// The Library's Boosts page and what it and the editor share (docs/implementation-status.md, "Boosts"): the list of this Profile's Boosts with a search box, a switch on each
// row, a menu (Rename, Delete) and "New Boost" for the page you are on. The rules are boost_policy.h's; the editor that opens from a row is boost_editor.cc. Compiled with the
// browser view.
#pragma once

#include <memory>
#include <string>

#include "base/functional/callback.h"
#include "base/functional/function_ref.h"
#include "crescent/boost_policy.h"

class BrowserWindowInterface;
class Profile;
namespace views {
class View;
}

namespace crescent {

// Library, Boosts: the page's body (the Library adds its rail).
std::unique_ptr<views::View> CreateBoostsPanel(BrowserWindowInterface* browser);

// The host of the active tab when a Boost can be made for it (a loaded http or https page with a host, in a regular window); empty when not.
std::string HostForNewBoost(BrowserWindowInterface* browser);

// A new Boost for the active tab's site, opened in the editor. False, and nothing made, when there is no such page or the Profile has the most Boosts there can be.
bool NewBoostForActivePage(BrowserWindowInterface* browser);

// The Boosts command: opens the Library on its Boosts page.
void ShowBoostsPage(BrowserWindowInterface* browser);

// Changes one Boost of `profile` as the list is stored now (read, edited, checked, written). False, and nothing written, when the Boost is gone or the edit leaves it invalid.
bool EditBoost(Profile* profile, const std::string& id, base::FunctionRef<void(boost::Boost&)> edit);

// The two dialogs of a Boost's menu, on the page and in the editor. Delete asks first ("Delete" or "Cancel"); `deleted` runs after a Boost was deleted.
void ShowRenameBoost(BrowserWindowInterface* browser, std::string id);
void ShowDeleteBoost(BrowserWindowInterface* browser, std::string id, base::OnceClosure deleted);

}  // namespace crescent
