// Copyright 2026 Crescent Authors. MIT License.
// The script that goes before a boost's script.js in its world (docs/plans/v0.2/themes-boosts-mods.md, A3): the `crescent` object. It holds the boost's variables and
// sends what the script asks for to the SuperBoost extension's worker. It does not say which boost it is: the browser tells that from the world the message came from.
// Pure. tests/superboost_shim.test.mjs runs the JavaScript against a stand-in for `chrome.runtime`.
#ifndef CRESCENT_SUPERBOOST_SHIM_H_
#define CRESCENT_SUPERBOOST_SHIM_H_

#include <string>
#include <string_view>

#include <native/core/config/boost_files.h>

namespace crescent {

// `text` as a JavaScript (and JSON) string literal with its quotes.
std::string SuperBoostJsString(std::string_view text);

std::string BuildSuperBoostShim(const config::BoostFile& file);

// What running a boost's command in its world evaluates: nothing where the shim is not.
// script.js as it is put on a document: inside a function, which runs only when the document it is in (the frame's own, not the page's) is HTML.
std::string SuperBoostGuardedCode(std::string_view code);

std::string BuildSuperBoostCommandCall(std::string_view name);

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_SHIM_H_
