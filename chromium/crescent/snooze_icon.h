// Copyright 2026 Crescent Authors. MIT License.
// The alarm clock of everything that says Snoozed (the sidebar's Snoozed header and its All Snoozed button, the Space menu's item, the panels' empty states, the Snoozed entry of the tab strip and the
// rows of the All Snoozed lists): Lucide's, below. (Until 2026-12-02 an original glyph of our own was drawn here.)
#pragma once

#include "chrome/browser/ui/color/chrome_color_id.h"
#include "ui/gfx/vector_icon_types.h"

namespace crescent {

// The sidebar indicator sits directly on the Space gradient.
inline constexpr ui::ColorId kSidebarSnoozeForeground = kColorTabForegroundInactiveFrameActive;
inline constexpr ui::ColorId kSidebarDueBackground = ui::kColorFrameActive;

// The alarm clock of the Snoozed entry, its card's rows and the sidebar's All Snoozed rows, and the alarm clock with a slash that takes its place under the pointer (Wake Now): Lucide's
// `alarm-clock` and `alarm-clock-off` (https://lucide.dev, ISC licence, Copyright (c) 2026 Lucide Icons and Contributors; THIRD_PARTY_NOTICES.md). Their own geometry, 24 by 24, stroke 2 with
// round caps; the strokes are drawn in the colour the caller gives (an icon's colour follows the theme), and the joins are Skia's default miter, not Lucide's round (the difference is the corner
// of the clock's hand and is below a pixel at the sizes used).
inline constexpr gfx::PathElement kAlarmClockPath[] = {
    gfx::CANVAS_DIMENSIONS, 24, gfx::STROKE, 2,
    // circle cx=12 cy=13 r=8
    gfx::CIRCLE, 12, 13, 8,
    // M12 9v4l2 2
    gfx::MOVE_TO, 12, 9, gfx::R_V_LINE_TO, 4, gfx::R_LINE_TO, 2, 2,
    // M5 3 2 6
    gfx::NEW_PATH, gfx::STROKE, 2, gfx::MOVE_TO, 5, 3, gfx::LINE_TO, 2, 6,
    // m22 6-3-3
    gfx::NEW_PATH, gfx::STROKE, 2, gfx::MOVE_TO, 22, 6, gfx::R_LINE_TO, -3, -3,
    // M6.38 18.7 4 21
    gfx::NEW_PATH, gfx::STROKE, 2, gfx::MOVE_TO, 6.38f, 18.7f, gfx::LINE_TO, 4, 21,
    // M17.64 18.67 20 21
    gfx::NEW_PATH, gfx::STROKE, 2, gfx::MOVE_TO, 17.64f, 18.67f, gfx::LINE_TO, 20, 21};
inline constexpr gfx::VectorIconRep kAlarmClockReps[] = {{kAlarmClockPath}};
inline constexpr gfx::VectorIcon kAlarmClockIcon(kAlarmClockReps, 1, "CrescentAlarmClock");
// The name the rest of the browser has always used for it.
inline constexpr gfx::VectorIcon kAlarmIcon(kAlarmClockReps, 1, "CrescentAlarm");

inline constexpr gfx::PathElement kAlarmClockOffPath[] = {
    gfx::CANVAS_DIMENSIONS, 24, gfx::STROKE, 2,
    // M6.87 6.87a8 8 0 1 0 11.26 11.26
    gfx::MOVE_TO, 6.87f, 6.87f, gfx::R_ARC_TO, 8, 8, 0, true, false, 11.26f, 11.26f,
    // M19.9 14.25a8 8 0 0 0-9.15-9.15
    gfx::NEW_PATH, gfx::STROKE, 2, gfx::MOVE_TO, 19.9f, 14.25f, gfx::R_ARC_TO, 8, 8, 0, false, false, -9.15f, -9.15f,
    // m22 6-3-3
    gfx::NEW_PATH, gfx::STROKE, 2, gfx::MOVE_TO, 22, 6, gfx::R_LINE_TO, -3, -3,
    // M6.26 18.67 4 21
    gfx::NEW_PATH, gfx::STROKE, 2, gfx::MOVE_TO, 6.26f, 18.67f, gfx::LINE_TO, 4, 21,
    // m2 2 20 20
    gfx::NEW_PATH, gfx::STROKE, 2, gfx::MOVE_TO, 2, 2, gfx::R_LINE_TO, 20, 20,
    // M4 4 2 6
    gfx::NEW_PATH, gfx::STROKE, 2, gfx::MOVE_TO, 4, 4, gfx::LINE_TO, 2, 6};
inline constexpr gfx::VectorIconRep kAlarmClockOffReps[] = {{kAlarmClockOffPath}};
inline constexpr gfx::VectorIcon kAlarmClockOffIcon(kAlarmClockOffReps, 1, "CrescentAlarmClockOff");

}  // namespace crescent
