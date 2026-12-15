// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <vector>

namespace crescent {

enum class LastTabWindow { kNormal, kPrivate, kOther };
enum class TabCloseKind { kUser, kPage, kProgrammatic, kWindow };

// Committed errors are documents too. Downloads and aborted loads do not commit.
inline bool LeftGeneratedBlank(bool primary, bool same_document, bool committed,
                               int marked_id, int current_id) {
  return primary && !same_document && committed && marked_id != current_id;
}

// Only a new same-document entry can increment the renderer's history length.
inline bool AddedSameDocumentEntry(bool same_document, bool replaced, bool traversal) {
  return same_document && !replaced && !traversal;
}

inline bool CanDeleteGeneratedBlank(int marked_id, int current_id,
                                    int candidate_id, bool marked) {
  return marked && candidate_id == marked_id && candidate_id != current_id;
}

struct LastTabState {
  bool closing;
  bool filler;
};

inline bool BlendBlankPageBar(bool active, bool marked, bool filler) {
  return active && marked && filler;
}

// Space membership matters to SpaceNeedsSurvivor. Here the whole window
// must empty, including pins, Favorites and pages in other Spaces.
inline bool WindowNeedsBlankTab(LastTabWindow window, TabCloseKind kind,
                                const std::vector<LastTabState>& tabs) {
  if (window != LastTabWindow::kNormal ||
      (kind != TabCloseKind::kUser && kind != TabCloseKind::kPage))
    return false;
  bool closing_page = false;
  for (const auto& tab : tabs) {
    if (!tab.closing) return false;
    if (!tab.filler) closing_page = true;
  }
  return closing_page;
}

}  // namespace crescent
