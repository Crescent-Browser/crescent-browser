// Copyright 2026 Crescent Authors. MIT License.
// The one place the browser process listens for the Mac running short of memory (docs/plans/memory.md, stage 1b). Each
// owner of something it can rebuild registers one hook for it; this gives them back on moderate and critical pressure
// (rules: memory_relief_policy.h). Nothing else in Crescent should listen for memory pressure on its own.
#pragma once

#include "base/functional/callback.h"
#include "crescent/memory_relief_policy.h"

namespace crescent {

// There is no gate across hooks: each owner protects what it is showing or animating, and nothing here knows what is on
// screen. An owner gives back what it safely can and answers true, and leaves the rest for a later signal.
//
// Called on the UI thread under pressure. Answers false only when its cache is in the middle of a short, bounded change
// (the sidebar backdrop while a blend or fade runs); it is then asked again a little later while the pressure lasts.
// Never answer false for a state that can be stuck.
using ReliefHook = base::RepeatingCallback<bool()>;

// Registers the hook for `kind`. The first call also starts the listening, so call it from the owner's own start, on the
// UI thread. Calling it again for the same kind changes nothing.
void RegisterMemoryRelief(ReliefKind kind, ReliefHook hook);

// True while the Mac is short of memory (moderate or critical pressure, as last signalled). For caches that fill again
// after a release: they should not keep, during the pressure, what they have just let go of. UI thread.
bool MemoryIsShort();

}  // namespace crescent
