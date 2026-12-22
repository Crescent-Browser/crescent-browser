// Copyright 2026 Crescent Authors. MIT License.
// Local State: which hosts the person allowed each of their own pages to load from, {<page id>: [<host>]} (v0.2 step 7, row 22; crescent/pages_service.h). Written only
// after a click of the person's in the page itself. It has no key in settings.toml and sync does not carry it, so no file, script or other computer can give it.
#ifndef CRESCENT_PAGES_CONSENT_PREFS_H_
#define CRESCENT_PAGES_CONSENT_PREFS_H_

namespace crescent {

inline constexpr char kPagesAllowedHostsPref[] = "crescent.pages.allowed_hosts";

// Profile preference: the hosts whose history the person let each page read, {<page id>: [<host>]} (row 23). Written only after a click of the person's in the page. Like the
// one above, no file, script or other computer can give it, and sync does not carry it.
inline constexpr char kPagesHistoryHostsPref[] = "crescent.pages.history_hosts";

}  // namespace crescent

#endif  // CRESCENT_PAGES_CONSENT_PREFS_H_
