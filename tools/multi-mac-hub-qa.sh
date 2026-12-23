#!/bin/bash
# Build or launch the Mac mini side of the multi-Mac test in a disposable browser profile.
set -euo pipefail
umask 077
repo=$(cd "$(dirname "$0")/.." && pwd)
cd "$repo"
case "${1:-}" in
  build)
    [[ $# == 1 ]] || { echo 'Usage: multi-mac-hub-qa.sh build' >&2; exit 2; }
    python3 tools/apply-chromium-patches.py
    python3 tools/stage-chromium.py
    python3 tools/build-chromium.py --target chrome
    printf 'Built from checkout %s\n' "$(git rev-parse HEAD)"
    ;;
  launch|launch-client)
    [[ $# -le 2 ]] || { echo 'Usage: multi-mac-hub-qa.sh launch|launch-client [app-bundle]' >&2; exit 2; }
    app=${2:-"$repo/.cache/chromium/src/out/Crescent/Crescent Browser.app"}
    info="$app/Contents/Info.plist"
    bundle_id=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$info")
    case "$bundle_id" in com.crescentbrowser.macos|com.crescentbrowser.macos.*) ;; *) echo "Unexpected bundle ID: $bundle_id" >&2; exit 1 ;; esac
    binary="$app/Contents/MacOS/$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$info")"
    [[ -x "$binary" ]] || { echo 'Crescent executable is missing' >&2; exit 1; }
    session=$(mktemp -d "${TMPDIR:-/tmp}/crescent-mac-hub.XXXXXX")
    # The mark of a data folder made for a test run (chromium/crescent/sync_qa_folder.h): a Hub's own word that it is a test Hub is kept only for a pairing made in one.
    mkdir -p "$session/profile/Crescent Sync QA"
    printf 'test run\n' > "$session/profile/Crescent Sync QA/mark"
    flags=(--no-first-run --no-default-browser-check --use-mock-keychain)
    if [[ "$1" == launch ]]; then
      # The client edits and traces only a Hub that says it is a test Hub.
      flags+=(--crescent-test-hub-qa)
      # The host's apply planner requires a real Space to materialize incoming Favorites.
      # Seed the registry before the first launch in this newly allocated directory.
      python3 - "$session/profile/Default" <<'PY'
import json
import sys
import uuid
from pathlib import Path

profile = Path(sys.argv[1])
profile.mkdir(parents=True, exist_ok=True)
space = {"id": str(uuid.uuid4()), "name": "QA Home"}
with (profile / "Preferences").open("x") as out:
    json.dump({"crescent": {"workspace_registry": {"version": 1, "spaces": [space]}}}, out)
PY
    else
      flags+=(--crescent-join-hub-qa)
    fi
    # Launch Services owns the app even after a short SSH or agent shell exits.
    /usr/bin/open -g -n "$app" --args --user-data-dir="$session/profile" "${flags[@]}" about:blank
    browser_pid=
    for attempt in {1..20}; do
      if lock=$(readlink "$session/profile/SingletonLock"); then
        candidate=${lock##*-}
        if [[ "$candidate" =~ ^[1-9][0-9]*$ ]] && kill -0 "$candidate" 2>/dev/null; then
          browser_pid=$candidate
          break
        fi
      fi
      sleep 1
    done
    [[ -n "$browser_pid" ]] || { echo "The QA browser did not open $session/profile" >&2; exit 1; }
    printf 'QA browser started. PID %s, data %s/profile\n' "$browser_pid" "$session"
    printf 'Bundle %s, version %s\n' "$bundle_id" "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$info")"
    printf 'Executable SHA-256: '; /usr/bin/shasum -a 256 < "$binary"
    if [[ "$1" == launch ]]; then
      echo 'In Settings → Account turn on Phone sync, save the test Recovery Kit privately, and confirm it.'
      echo 'Report HUB READY once the Hub is listening. Share its LAN address and port.'
    else
      echo 'In Settings → Account open Join a personal Hub (QA). Compare the check number on both Macs before approving on the Hub.'
    fi
    ;;
  *)
    echo 'Usage: multi-mac-hub-qa.sh build | launch [app-bundle] | launch-client [app-bundle]' >&2
    exit 2
    ;;
esac
