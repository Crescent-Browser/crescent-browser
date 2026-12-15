// Copyright 2026 Crescent Authors. MIT License.
// Site icons of pinned pages and Favorites travel with sync (SPEC 6.12, docs/plans/sync-favicons.md): a computer that holds an icon for a page the Hub has none for writes it as `icon.<img>` and
// `iconpage.<page>` records, and a computer that has none for a page the vault has one for stores the picture in its own icon store, so that pins and Favorites show their icons before the
// pages are opened. The Hub computer also deletes records nothing keeps any more. Everything that can be decided without the browser is native/core/sync/icon_sync.h and
// crescent/site_icon_sync_policy.h; this is the browser's part: reading the vault, the icon store (FaviconService) and the windows, decoding in the sandboxed parser, and writing.
// UI thread only.
#ifndef CRESCENT_SITE_ICON_SYNC_H_
#define CRESCENT_SITE_ICON_SYNC_H_

namespace crescent {

// A normal window has opened (any Profile): sync's own looks start with the first, and a Profile that has just opened a window is reconciled again.
void NoteWindowForSiteIconSync();
// The Hub computer's apply round, or a joined computer's, is over: the vault may hold new icon records, and the pages may be new. (A joined computer reads only the Profiles it has linked to
// its Hub, which each pass asks MacSync for as it begins; the Hub computer reads them all.)
void SiteIconSyncRoundApplied();

}  // namespace crescent

#endif  // CRESCENT_SITE_ICON_SYNC_H_
