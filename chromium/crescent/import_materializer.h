// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <cstddef>
#include <optional>

class BrowserWindowInterface;
class Profile;

namespace crescent {

// Creates the imported pages of this window's Profile that are not native
// tabs yet — Favorites, and the pins and Today tabs of the active Space — as
// unloaded tabs (each loads when first opened), in source order: a pin with
// its Space, folder, custom name and Favorite flag, a page that was open in
// the source browser as an ordinary tab of Today. Then marks them
// materialized in the import record. Other Spaces' pages are created when
// the Space is first opened. Runs in batches; no-op when nothing is pending.
void MaterializeImportedPins(BrowserWindowInterface* browser);

// While pins are being created for the window's Profile: how many exist so
// far out of the run's total. Shown in the sidebar.
struct ImportedPinProgress {
  size_t created = 0;
  size_t total = 0;
};
std::optional<ImportedPinProgress> ImportedPinsInProgress(BrowserWindowInterface* browser);

// Whether batches of imported pins are still queued for the Profile (a run that has begun and not finished). A Space's tabs cannot be moved to another Space meanwhile (the pairs a finished batch
// made are joined only when the run ends, and a queued batch would make pins in the Space they left).
bool ImportedPinsBeingMade(Profile* profile);

}  // namespace crescent
