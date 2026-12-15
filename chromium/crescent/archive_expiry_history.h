// Copyright 2026 Crescent Authors. MIT License.
// Removes from the closed-tab history (sessions::TabRestoreService, which the Archive and Recently Closed in the History menu
// share) the entries the Archive's 60 days have expired (crescent/archive_expiry_policy.h), and has the history saved without
// them. Header only, over components/sessions alone, so that archive_record_smoke drives it on a real service and
// archive_views.cc (ExpireArchive) uses the same code.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/logging.h"
#include "components/sessions/core/session_id.h"
#include "components/sessions/core/tab_restore_service.h"
#include "components/sessions/core/tab_restore_types.h"
#include "crescent/archive_expiry_policy.h"

namespace crescent {

// Every tab an entry of the closed-tab history holds, of whatever kind.
inline std::vector<const sessions::tab_restore::Tab*> EveryTabOf(const sessions::tab_restore::Entry& entry) {
  using namespace sessions::tab_restore;
  std::vector<const Tab*> tabs;
  if (entry.type == TAB) {
    tabs.push_back(&static_cast<const Tab&>(entry));
  } else if (entry.type == WINDOW) {
    for (const auto& tab : static_cast<const Window&>(entry).tabs) tabs.push_back(tab.get());
  } else if (entry.type == GROUP) {
    for (const auto& tab : static_cast<const Group&>(entry).tabs) tabs.push_back(tab.get());
  } else if (entry.type == SPLIT) {
    for (const auto& tab : static_cast<const Split&>(entry).tabs) tabs.push_back(tab.get());
  }
  return tabs;
}

// A key and value that a tab of the history holds, preferring the tabs of the entries in `going`: setting a tab's data
// to what it holds is the one change to the history that changes nothing and has it written out in full, which is how
// a removal reaches the disk (RemoveEntryById alone only forgets the entry until the browser quits).
inline std::optional<std::pair<std::string, std::string>> SomeTabData(const sessions::TabRestoreService::Entries& entries,
                                                                      const std::set<SessionID>& going) {
  for (const bool in_going : {true, false}) {
    for (const auto& entry : entries) {
      if (going.contains(entry->id) != in_going) continue;
      for (const auto* tab : EveryTabOf(*entry)) {
        if (tab && !tab->extra_data.empty()) return *tab->extra_data.begin();
      }
    }
  }
  return std::nullopt;
}

// The entries of `service` (read already) that closed 60 or more days before `now_ms` go; the rest stay, in their order. An
// entry with no time, or one in the future, stays (IsArchiveEntryExpired). Returns how many went.
inline size_t ExpireClosedTabHistory(sessions::TabRestoreService* service, int64_t now_ms) {
  if (!service || !service->IsLoaded()) return 0;
  std::set<SessionID> going;
  for (const auto& entry : service->entries()) {
    if (IsArchiveEntryExpired(entry->timestamp.is_null() ? 0 : entry->timestamp.InMillisecondsSinceUnixEpoch(), now_ms))
      going.insert(entry->id);
  }
  if (going.empty()) return 0;
  const size_t count = going.size();
  if (count == service->entries().size()) {
    service->ClearEntries();  // writes the empty history
    return count;
  }
  if (const auto data = SomeTabData(service->entries(), going)) {
    service->ReplaceTabData(data->first, data->second, data->second);
  } else {
    // Unreachable in practice: every tab Crescent records carries its Space, folder and identity as tab data (PopulateStash
    // writes them for every closed tab), so some tab always has data to have the history saved by. A history of tabs that
    // carry none was written by a build without Crescent; then the entries are removed for this run only and removed again
    // at the next start. There is no safe API to save it otherwise: ClearEntries plus adding back what was kept would
    // reorder or lose entries.
    LOG(WARNING) << "Archive: expired entries removed for this run only: no tab data to have the history saved by";
  }
  for (const SessionID id : going) service->RemoveEntryById(id);
  return count;
}

}  // namespace crescent
