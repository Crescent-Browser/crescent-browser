// Copyright 2026 Crescent Authors. MIT License.
// The window that asks the person when a running mod first asks about history (v0.2 step 7, row 23). It is Crescent's own dialog, over the browser window given, with the
// guard of a mod's turn-on against a press that was not meant (code_trust_prompt.cc, which defines this and is compiled into the browser). Only its Allow button gives
// anything; no script, file or command does. macOS and Linux, as mods are.
#ifndef CRESCENT_MOD_HISTORY_PROMPT_H_
#define CRESCENT_MOD_HISTORY_PROMPT_H_

#include <cstdint>
#include <string>
#include <vector>

class BrowserWindowInterface;

namespace crescent {

// Asks for the history permissions among `optional` for the sites `hosts`, for the mod `mod_id` running the content `content_hash`, shown as `name`. True when the window
// is up now; false when nothing was asked (no engine there, another review is open, or nothing to ask for).
bool AskForModHistory(BrowserWindowInterface* window, const std::string& mod_id, const std::string& content_hash, uint64_t turn_on, const std::string& name,
                      const std::vector<std::string>& optional, const std::vector<std::string>& hosts);

}  // namespace crescent

#endif  // CRESCENT_MOD_HISTORY_PROMPT_H_
