#!/bin/zsh
# Copyright 2026 Crescent Authors. MIT License.
# Bring Welcome (the setup window) back on a test Profile the way the app does it itself: quit the browser, mark first run as pending in Local State, relaunch.
#
#   CRESCENT_APP=... CRESCENT_ACCOUNTS_ORIGIN=<dev service> tools/two-mac-qa/reopen-welcome.sh <profile-dir> <port>
#
# Welcome is a WINDOW of its own (the ProfilePicker's first-run window), never a tab. Do not open it with a debugging-port createTarget or by sending a tab
# to chrome://crescent-welcome/: the app moves such a tab out of the browser window. This sets Local State crescent.first_run_pending=true and
# browser.first_run_finished=false, then runs launch.sh on the same Profile, so the app resumes setup in its own window.
# The browser is asked to quit the normal macOS way by launch.sh's own restart; this script edits Local State only while that Profile's app is not running.
set -eu
[[ $# == 2 ]] || { print -u2 'usage: reopen-welcome.sh <profile-dir> <port>'; exit 64; }
profile=$1; port=$2
app=${CRESCENT_APP:-"$HOME/Applications/Crescent Dev/Crescent Browser.app"}
binary="$app/Contents/MacOS/Crescent Browser"
[[ -f $profile/Local State ]] || { print -u2 "$profile has no Local State (use launch.sh --new first)"; exit 66; }
for pid in $(pgrep -f "^$binary" || true); do
  # Only a browser that uses THIS Profile directory is asked to quit; any other Crescent window is left alone.
  if ps -o command= -p "$pid" | grep -qE -- "--user-data-dir=$profile( |\$)"; then
    osascript -l JavaScript -e "ObjC.import('AppKit'); var a=\$.NSRunningApplication.runningApplicationWithProcessIdentifier($pid); if (a) a.terminate" >/dev/null 2>&1 || true
  fi
done
for i in {1..80}; do
  running=0
  for pid in $(pgrep -f "^$binary" || true); do ps -o command= -p "$pid" | grep -qE -- "--user-data-dir=$profile( |\$)" && running=1; done
  (( running )) || break
  sleep 0.25
done
(( running == 0 )) || { print -u2 'the browser on that Profile did not quit; nothing was changed'; exit 75; }
python3 -I - "$profile/Local State" <<'PY'
import json, sys
path = sys.argv[1]
state = json.load(open(path))
state.setdefault('crescent', {})['first_run_pending'] = True
state.setdefault('browser', {})['first_run_finished'] = False
json.dump(state, open(path, 'w'))
print('Local State: crescent.first_run_pending=true, browser.first_run_finished=false')
PY
exec "${0:h}/launch.sh" "$profile" "$port"
