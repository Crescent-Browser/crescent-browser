// Copyright 2026 Crescent Authors. MIT License.
// Who an extension is to chrome.crescent (v0.2 step 7, PR 15): reads what Chromium and the mods engine know of an extension and a Profile as ModCallerFacts
// (mod_api_permissions.h) and gives the kind of caller the gate judges. One function, used by the handlers of every method and by the event router, so a call and an event are
// judged on the same facts.
//
// On Windows there is no mods engine (mods are POSIX only for now), so no extension is a mod there and every call is refused.
#ifndef CRESCENT_MOD_API_CALLER_H_
#define CRESCENT_MOD_API_CALLER_H_

#include <native/core/config/mod_api_gate.h>

class Profile;

namespace extensions {
class Extension;
}

namespace crescent {

class ModsEngine;

// `profile` is the Profile the call or the event is in (a Private window's Profile for a call from a Private window); `extension` is null for a caller that is no extension;
// `engine` is the mods engine of the original Profile (null before the extension system is ready, and always on Windows).
config::ModApiCaller ClassifyExtension(Profile* profile, const extensions::Extension* extension, const ModsEngine* engine);

}  // namespace crescent

#endif  // CRESCENT_MOD_API_CALLER_H_
