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
    mode=$1
    shift
    usage='Usage: multi-mac-hub-qa.sh launch|launch-client [app-bundle] [-- --switch ...]'
    # Extra browser switches follow a "--": for a theme sync test, give each copy its own config folder (--crescent-config-dir=<folder>), which a test copy needs before it may write
    # themes. The profile folder is this script's own and cannot be replaced.
    app=
    if [[ $# -gt 0 && "$1" != -- ]]; then
      app=$1
      shift
    fi
    extra=()
    if [[ $# -gt 0 ]]; then
      [[ "$1" == -- ]] || { echo "$usage" >&2; exit 2; }
      shift
      extra=("$@")
    fi
    for switch in ${extra[@]+"${extra[@]}"}; do
      [[ "$switch" == --* ]] || { echo "Not a switch: $switch" >&2; echo "$usage" >&2; exit 2; }
      case "$switch" in --user-data-dir|--user-data-dir=*) echo 'The data folder is made by this script; --user-data-dir cannot be passed' >&2; exit 2 ;; esac
    done
    app=${app:-"$repo/.cache/chromium/src/out/Crescent/Crescent Browser.app"}
    info="$app/Contents/Info.plist"
    bundle_id=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$info")
    case "$bundle_id" in com.crescentbrowser.macos|com.crescentbrowser.macos.*) ;; *) echo "Unexpected bundle ID: $bundle_id" >&2; exit 1 ;; esac
    binary="$app/Contents/MacOS/$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$info")"
    [[ -x "$binary" ]] || { echo 'Crescent executable is missing' >&2; exit 1; }
    session=$(mktemp -d "${TMPDIR:-/tmp}/crescent-mac-hub.XXXXXX")
    flags=(--no-first-run --no-default-browser-check --use-mock-keychain)
    if [[ "$mode" == launch ]]; then
      # The host's apply planner requires a real Space to materialize incoming Favorites.
      # Seed the registry before the first launch in this newly allocated directory.
      python3 - "$session/profile/Default" <<'PY'
import json
import sys
import uuid
from pathlib import Path

profile = Path(sys.argv[1])
profile.mkdir(parents=True)
space = {"id": str(uuid.uuid4()), "name": "QA Home"}
with (profile / "Preferences").open("x") as out:
    json.dump({"crescent": {"workspace_registry": {"version": 1, "spaces": [space]}}}, out)
PY
    else
      flags+=(--crescent-join-hub-qa)
    fi
    # Launch Services owns the app even after a short SSH or agent shell exits.
    /usr/bin/open -g -n "$app" --args --user-data-dir="$session/profile" "${flags[@]}" ${extra[@]+"${extra[@]}"} about:blank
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
    if [[ "$mode" == launch ]]; then
      echo 'In Settings → Account turn on Phone sync, save the test Recovery Kit privately, and confirm it.'
      echo 'Report HUB READY once the Hub is listening. Share its LAN address and port.'
    else
      echo 'In Settings → Account open Join a personal Hub (QA). Compare the check number on both Macs before approving on the Hub.'
    fi
    ;;
  *)
    echo 'Usage: multi-mac-hub-qa.sh build | launch [app-bundle] [-- --switch ...] | launch-client [app-bundle] [-- --switch ...]' >&2
    exit 2
    ;;
esac
