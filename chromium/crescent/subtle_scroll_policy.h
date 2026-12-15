// Copyright 2026 Crescent Authors. MIT License.
// How Crescent's scroll bars look (crescent/subtle_scroll.h): no track and no background, only a thin,
// translucent thumb in the panel's own text colour (light on a dark panel, dark on a light one) that
// shows while the panel scrolls or the pointer is over it, and fades away. Pure; tested in
// sidebar_policy_smoke.
#pragma once

#include <cstdint>

namespace crescent {

enum class SubtleThumbState { kIdle, kHovered, kPressed };

// The bar's whole thickness: the pointer's target. Only the thumb inside it is drawn.
inline constexpr int kSubtleScrollThickness = 12;
// The thumb's cross-axis size, and the gap between it and the edge of the panel.
inline constexpr int kSubtleThumbWidth = 4;
inline constexpr int kSubtleThumbWidthHovered = 6;
inline constexpr int kSubtleThumbEdgeGap = 3;
// The shortest the thumb gets, however long the content.
inline constexpr int kSubtleThumbMinLength = 32;

// The thumb's opacity out of 255: faint at rest, firmer under the pointer and while dragged. The ink
// is the panel's text colour, so the same alphas read on every theme.
inline constexpr uint8_t SubtleThumbAlpha(SubtleThumbState state) {
  return state == SubtleThumbState::kPressed ? 0xB3 : state == SubtleThumbState::kHovered ? 0x8C : 0x59;
}

inline constexpr int SubtleThumbWidth(SubtleThumbState state) {
  return state == SubtleThumbState::kIdle ? kSubtleThumbWidth : kSubtleThumbWidthHovered;
}

}  // namespace crescent
