#!/bin/sh
# Copyright 2026 Crescent Authors. MIT License.
# Compiles and runs the pure-policy blocks of the Chromium smoke tests on a computer with no Chromium build: each block sits between "// BEGIN <name>" and "// END <name>" markers in its smoke
# source and uses only its policy header and Check(). Same flags as the Chromium build (-Wshadow -Werror). A block whose code is partly in .cc files (portable, standard library only) names them,
# and a header that is not one of chromium/crescent/ by its path from the repository root. Usage: tools/check-policy-smokes.sh [clang++]
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
cxx=${1:-clang++}
work=$(mktemp -d "${TMPDIR:-/tmp}/crescent-policy-smokes.XXXXXX")
trap 'rm -rf "$work"' EXIT
crescent="$here/chromium/crescent"

# name | source file | headers it needs | calls (the functions the block defines that main runs) | using lines | .cc files to build with it
run_block() {
  name=$1; source=$2; headers=$3; calls=$4; usings=$5; sources=${6:-}
  {
    printf '#include <stdio.h>\n#include <algorithm>\n#include <functional>\n#include <map>\n#include <memory>\n#include <optional>\n#include <set>\n#include <string>\n#include <iostream>\n#include <type_traits>\n#include <vector>\n'
    for header in $headers; do
      case $header in
        */*) printf '#include "%s"\n' "$header" ;;
        *) printf '#include "crescent/%s"\n' "$header" ;;
      esac
    done
    printf 'namespace {\nint g_checks = 0, g_failures = 0;\n[[maybe_unused]] void Check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_failures; fprintf(stderr, "FAIL %%s\\n", what.c_str()); } }\n'
    printf '%s\n' "$usings"
    awk -v begin="// BEGIN $name" -v end="// END $name" 'index($0, begin) == 1 { on = 1 } on { print } index($0, end) == 1 { on = 0 }' "$source"
    printf 'template <typename F> void Run(F f) { if constexpr (std::is_void_v<decltype(f())>) f(); else if (!f()) ++g_failures; }\n'
    printf 'void RunAll() {\n'
    for call in $calls; do printf '  Run(%s);\n' "$call"; done
    printf '}\n}  // namespace\nint main() { RunAll(); printf("%%d checks, %%d failures\\n", g_checks, g_failures); return g_failures == 0 ? 0 : 1; }\n'
  } > "$work/$name.cc"
  built=""
  for file in $sources; do
    object="$work/$name-$(basename "$file" .cc).o"
    "$cxx" -std=c++20 -Wall -Wextra -Wshadow -Werror -I "$here/chromium" -I "$here" -c "$here/$file" -o "$object"
    built="$built $object"
  done
  "$cxx" -std=c++20 -Wall -Wextra -Wshadow -Werror -I "$here/chromium" -I "$here" "$work/$name.cc" $built -o "$work/$name"
  # A smoke that fails stops the script (inside `echo "$(...)"` its exit status would be lost).
  if result=$("$work/$name"); then echo "$name: $result"; else echo "$name: $result"; exit 1; fi
}

run_block first-pull-smoke "$crescent/mac_sync_smoke.cc" "first_pull_policy.h" \
  "FirstPullDoneRule FirstPullInterrupted FirstPullNoExtraProfiles FirstPullEscape FirstPullFlagAcrossRestart FirstPullWindowsAndReveal FirstPullCrashIdempotent FirstPullJoinBeforeLink FirstPullApplyOutstanding FirstPullWriteFailures FirstPullQueue FirstPullQuitThenRelaunch FirstPullKeepDestination FirstPullReservationClaim FirstPullMarkerOrder FirstPullForeignFolder FirstPullMarkerRefused FirstPullHoldTargets FirstPullOrderedLaunches FirstPullRestricted FirstPullStalePendingLink FirstPullRejectedPending FirstPullNoWindow FirstPullRevealIndex FirstPullBackoff FirstPullFillsAfterEscape FirstPullRejoinById" \
  "using namespace crescent::mac_sync;"
if grep -q "BEGIN import-default-smoke" "$crescent/browser_import_smoke.cc"; then
  run_block import-default-smoke "$crescent/browser_import_smoke.cc" "import_default_policy.h" \
    "import_default_smoke::CheckImportDefaultPlanning import_default_smoke::CheckImportDefaultFailureRetryUndo import_default_smoke::CheckUndoKeepsLaterWork import_default_smoke::CheckUndoKeepsLaterReplacements import_default_smoke::CheckWelcomeFolderTarget import_default_smoke::CheckBookmarkUndoRetryAfterFailedFlush" ""
fi
run_block hosted-move-smoke "$crescent/hosted_move_smoke.cc" "hosted_move_policy.h" \
  "HostedWhatNext HostedHolds HostedAccountPick HostedStartRules HostedDemoteCrashes HostedSwapCrashes HostedQaLines" ""
run_block hosted-move-text-smoke "$crescent/hosted_move_text_smoke.cc" "hosted_move_text.h" \
  "TextEveryCard TextProgressAndSizes TextOffers TextRefusals TextNeedsAndStands TextQaLines" ""
run_block hosted-follow-smoke "$crescent/hosted_follow_smoke.cc" "hosted_follow_policy.h" \
  "FollowReasons FollowMay FollowTiming FollowChain FollowToCloud FollowToComputer FollowNothingToDo FollowRemoved FollowCancelled FollowStops FollowUnkept FollowWords" ""
run_block keychain-retry-smoke "$crescent/keychain_retry_smoke.cc" "keychain_retry_policy.h" \
  "RetryNothingToAsk RetryQuietNeverAsks RetryAsksOncePerClick RetryJoinsCallers RetryFailedAnswerForgotten RetryKeepsWhatWasAllowed RetryNobodyToTell RetryBrowserLate RetryFromInsideAnAnswer RetryLayouts" ""
run_block hub-move-hosted-smoke "$crescent/hub_move_hosted_smoke.cc" "hub_move_policy.h" \
  "CloudFrozenHub CloudOfferAnswers CloudAccepting CloudHistory CloudFounding CloudGoneFolders" ""
run_block plan-end-smoke "$crescent/plan_end_smoke.cc" "plan_end_engine.h plan_end_policy.h native/core/sync/json.h" \
  "PlanEndRules PlanEndTable PlanEndMoves PlanEndCancel PlanEndChoices PlanEndKeeping PlanEndAccounts PlanEndGuards PlanEndRestarts PlanEndSimulation" "" \
  "chromium/crescent/plan_end_engine.cc native/core/sync/json.cc"
run_block plan-end-text-smoke "$crescent/plan_end_text_smoke.cc" "plan_end_text.h" \
  "TextPanelCases TextList TextSettingsCases TextConfirm TextCodes TextSidebar TextQaCases TextEverything" ""
run_block recovery-kit-name-smoke "$crescent/phone_sync_smoke.cc" "recovery_kit_name.h" \
  "KitDownloadNames" ""
run_block hub-chip-smoke "$crescent/hub_chip_smoke.cc" "hub_presence_policy.h sync_status_policy.h" \
  "ChipNothing ChipClient ChipHub ChipNeeds PresenceCounts ChipRoom" ""
run_block theme-popover-smoke "$crescent/theme_popover_smoke.cc" "theme_popover_policy.h scroll_hint_policy.h" \
  "PopoverPlacement PopoverNeverOverRight PopoverScreenEdges PopoverHeader PopoverBody HintShows HintPage HintNudge HintMeasures" ""
run_block attention-dot-smoke "$crescent/attention_dot_smoke.cc" "attention_dot.h" \
  "DotRed DotApartFromTheFavicon DotNarrowTile DotRightToLeft DotShows" ""
