// Copyright 2026 Crescent Authors. MIT License.
// The list of sites with blocking off follows the data (content_blocking_policy.h, "The list follows the data"): when the history service deletes ALL history, whoever asked (a
// chrome.history.deleteAll() of an extension, the Clear Browsing Data dialog, a policy), the Profile's list is emptied. Attached when the history service is built; it lives as
// long as the Profile and lets go of the service when the service is deleted. Nothing is sent anywhere.
#pragma once

namespace content {
class BrowserContext;
}

namespace history {
class HistoryService;
}

namespace crescent {

// Starts watching `history` for the Profile (once for each Profile).
void AttachSitesOffHistoryObserver(content::BrowserContext* context, history::HistoryService* history);

}  // namespace crescent
