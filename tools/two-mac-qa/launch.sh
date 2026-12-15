#!/bin/zsh
# Copyright 2026 Crescent Authors. MIT License.
# Start (or restart) a dev build on a disposable test Profile with a loopback-only debugging port, and print the pages it opened.
#
#   CRESCENT_APP="$HOME/Applications/Crescent Dev/Crescent Browser.app" \
#   CRESCENT_ACCOUNTS_ORIGIN=<the dev account service origin> \
#   tools/two-mac-qa/launch.sh [--new] <profile-dir> <port>
#
# <profile-dir> is a directory you own that holds only test data (use --new to create it empty, mode 700, with a sibling "sources" folder so
# no real browser's data can be imported). The same directory run again resumes that Profile: Welcome opens where setup stopped.
# A browser of this app already running on the SAME Profile directory is asked to quit first (macOS "quit", not a kill); every other Crescent, on any other directory, is left alone.
# CRESCENT_ACCOUNTS_ORIGIN must be a development service: it is refused unless its host contains "dev". Never point this at production.
set -eu
umask 077
fresh=0
if [[ ${1:-} == --new ]]; then fresh=1; shift; fi
[[ $# == 2 ]] || { print -u2 'usage: launch.sh [--new] <profile-dir> <port>'; exit 64; }
profile=$1; port=$2
[[ $port == <1024-65535> ]] || { print -u2 'the port must be 1024-65535'; exit 64; }
app=${CRESCENT_APP:-"$HOME/Applications/Crescent Dev/Crescent Browser.app"}
origin=${CRESCENT_ACCOUNTS_ORIGIN:-}
[[ -n $origin ]] || { print -u2 'set CRESCENT_ACCOUNTS_ORIGIN to the development account service (https://...)'; exit 64; }
[[ $origin == https://*dev* ]] || { print -u2 "refusing $origin: a test run must use a development service"; exit 64; }
binary="$app/Contents/MacOS/Crescent Browser"
[[ -x $binary ]] || { print -u2 "no executable at $binary"; exit 66; }
if (( fresh )); then
  [[ ! -e $profile ]] || { print -u2 "$profile already exists; choose a new directory or drop --new"; exit 73; }
  mkdir -p "$profile" "${profile:h}/sources"
fi
[[ -d $profile ]] || { print -u2 "$profile is not a directory (use --new to create it)"; exit 66; }
# Only a browser running on THIS Profile directory is asked to quit; another Crescent (a person's own test browser on another directory) is never touched.
on_profile() { ps -o command= -p "$1" 2>/dev/null | grep -qE -- "--user-data-dir=$profile( |\$)"; }
for pid in $(pgrep -f "^$binary" || true); do
  on_profile $pid || continue
  osascript -l JavaScript -e "ObjC.import('AppKit'); var a=\$.NSRunningApplication.runningApplicationWithProcessIdentifier($pid); if (a) a.terminate" >/dev/null 2>&1 || true
done
for i in {1..80}; do
  running=0
  for pid in $(pgrep -f "^$binary" || true); do on_profile $pid && running=1; done
  (( running )) || break
  sleep 0.25
done
# A clean environment: `open` passes ours on, and an agent host (T3 Code) kills every app carrying its session's
# variables when that session ends, which looks like a browser crash ("Restore pages?").
env -i HOME="$HOME" USER="$USER" LOGNAME="$LOGNAME" SHELL=/bin/zsh PATH=/usr/bin:/bin:/usr/sbin:/sbin TMPDIR="$TMPDIR" \
  LANG="${LANG:-en_US.UTF-8}" /usr/bin/open -n "$app" --args --user-data-dir="$profile" --no-default-browser-check --disable-features=MacAppCodeSignClone \
  --crescent-accounts-origin="$origin" --crescent-import-source-root="${profile:h}/sources" \
  --remote-debugging-port=$port --remote-debugging-address=127.0.0.1
for i in {1..80}; do curl -s -m 1 "http://127.0.0.1:$port/json/list" >/dev/null && break; sleep 0.25; done
sleep 3
curl -s "http://127.0.0.1:$port/json/list" | python3 -I -c 'import json,sys; [print(t["type"], t["url"][:70]) for t in json.load(sys.stdin) if t["type"]=="page"]'
