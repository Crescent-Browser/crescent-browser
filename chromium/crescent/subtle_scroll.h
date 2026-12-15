// Copyright 2026 Crescent Authors. MIT License.
// One scroll bar for every Crescent-owned scrolling panel in the window (Library, Settings, Move to,
// Snapshots, the Space theme editor, folder previews, ...): no track and no background, a thin
// translucent thumb that follows the panel's own text colour and fades out when idle. It never asks
// macOS for its scroller style, so "Show scroll bars: Always" doesn't bring back the wide legacy
// track. Web pages keep their own scroll bars; so does Chromium's sidebar tab list, which already
// draws a thin thumb of the same kind (tabs::RoundedScrollBar). The look is crescent/subtle_scroll_policy.h.
#pragma once

#include <memory>

#include "chrome/browser/ui/color/chrome_color_id.h"
#include "ui/color/color_variant.h"
#include "ui/views/controls/scroll_view.h"

namespace crescent {

// Replaces `scroll`'s bars with the subtle ones. Call right after creating the view (subclasses of
// ScrollView: in their constructor). `ink` is the colour of the panel's text; the thumb is that colour,
// translucent. The scroll bar modes (hidden, disabled) are the view's own and are kept.
void UseSubtleScrollBars(views::ScrollView* scroll,
                         ui::ColorVariant ink = ui::ColorVariant(kColorToolbarButtonIcon));

// Replaces only `scroll`'s horizontal bar with the subtle one that does not fade: it stays in view for
// as long as the content overflows sideways (a thin faint track and the thumb). Never paints through
// NativeTheme (which the macOS one cannot do for scroll parts).
void UseShownHorizontalScrollBar(views::ScrollView* scroll,
                                 ui::ColorVariant ink = ui::ColorVariant(kColorToolbarButtonIcon));

// A ScrollView with the subtle bars (its background is the caller's to set).
std::unique_ptr<views::ScrollView> MakeSubtleScrollView(
    ui::ColorVariant ink = ui::ColorVariant(kColorToolbarButtonIcon));

}  // namespace crescent
