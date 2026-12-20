#!/bin/sh
# Copyright 2026 Crescent Authors. MIT License.
# Puts a staged copy of the app in place of the running one after the running one has quit (docs/plans/in-app-updater.md, "The swap"). The
# browser starts this detached as soon as the update is staged and keeps going about its business: the script waits for the browser to exit, however
# it exits, then swaps. An ordinary quit swaps and does not open the app; "Restart to update" first creates the file STAGEDIR/relaunch, and then the
# script opens the new app (once, with --restore-last-session and the switches the file lists) after the swap. A quit that is called off removes that file again.
#
#   swap_app.sh PID CURRENT STAGED BACKUP LOG MODE REQUIREMENT
#
# PID          the browser's process id: nothing moves until it is gone (no time limit: the browser may run for days)
# CURRENT      the app bundle that is running, for example /Applications/Crescent Browser.app
# STAGED       the verified new bundle: STAGEDIR/Crescent Browser.app, on the same volume as CURRENT, in a folder named .CrescentUpdate-*
# BACKUP       where CURRENT goes meanwhile: a path named previous.app that does not exist yet, on the same volume (inside STAGEDIR)
# LOG          a file this script appends its steps to
# MODE         normal | no-open (swap, never open: the tests) | test-open (run $CRESCENT_SWAP_TEST_OPEN instead of open: the tests)
# REQUIREMENT  a codesign requirement text beginning with "=" that STAGED must satisfy right before the swap (the release's Team ID and
#              identifier); "plain" for a plain deep strict verification only; "skip" for none (the tests)
#
# STAGEDIR (the folder holding STAGED) also holds .swap.pid (this script's process id, so that another browser does not delete the folder while
# the swap is pending) and the file `relaunch`. When it is done the script removes STAGEDIR.
#
# Timing knobs (CRESCENT_SWAP_LAUNCH_POLLS, CRESCENT_SWAP_STAY_UP, CRESCENT_SWAP_BACKUP_POLLS, CRESCENT_SWAP_QUIET_POLLS) are read only when MODE is
# not "normal": the helper inherits the browser's environment, and the release must not be steered by it.
#
# Exit 0: the new app is in place. 1: nothing was changed, or CURRENT was put back. 2: it could not even put CURRENT back (the log names both bundles).
PID="$1"; CURRENT="$2"; STAGED="$3"; BACKUP="$4"; LOG="$5"; MODE="${6:-normal}"; REQUIREMENT="${7:-plain}"

log() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$1" >>"$LOG" 2>/dev/null; }

if [ -z "$PID" ] || [ -z "$CURRENT" ] || [ -z "$STAGED" ] || [ -z "$BACKUP" ] || [ -z "$LOG" ]; then
  echo "usage: swap_app.sh PID CURRENT STAGED BACKUP LOG [MODE [REQUIREMENT]]" >&2
  exit 1
fi
STAGEDIR=$(dirname "$STAGED")
case "$(basename "$STAGEDIR")" in
  .CrescentUpdate-*) ;;
  *) log "the staged bundle is not in a .CrescentUpdate-* folder: refusing"; exit 1 ;;
esac
case "$(basename "$BACKUP")" in
  previous.app) ;;
  *) log "the backup is not named previous.app: refusing"; exit 1 ;;
esac
LOCK="$STAGEDIR/.swap.pid"
MARKER="$STAGEDIR/relaunch"
printf '%s\n' "$$" >"$LOCK" 2>/dev/null

if [ "$MODE" = normal ]; then
  LAUNCH_POLLS=150; STAY_UP=5; BACKUP_POLLS=150; QUIET_POLLS=150
else
  LAUNCH_POLLS="${CRESCENT_SWAP_LAUNCH_POLLS:-150}"; STAY_UP="${CRESCENT_SWAP_STAY_UP:-5}"; BACKUP_POLLS="${CRESCENT_SWAP_BACKUP_POLLS:-150}"
  QUIET_POLLS="${CRESCENT_SWAP_QUIET_POLLS:-150}"
fi

# Whether a process was started from inside the folder $1, by its arguments (pgrep never lists itself, which a ps | grep would). It cannot find a
# process that runs from a folder that has been renamed since (its arguments keep the old path).
running_from() { /usr/bin/pgrep -f -- "$(printf '%s/' "$1" | sed 's/[][\\.*^$+?(){}|/]/\\&/g')" >/dev/null 2>&1; }
# Whether any process has a file of the bundle $1 open (its executables, frameworks and helpers; mapped code counts), which holds after the bundle
# was renamed. Without lsof this falls back to the arguments.
LSOF=
for candidate in /usr/sbin/lsof /usr/bin/lsof; do [ -x "$candidate" ] && LSOF="$candidate" && break; done
bundle_in_use() {
  [ -n "$LSOF" ] || { running_from "$1"; return; }
  root="$1"
  set --
  for file in "$root"/Contents/MacOS/* "$root"/Contents/Frameworks/*.framework/Versions/*/* "$root"/Contents/Frameworks/*.framework/Versions/*/Helpers/*.app/Contents/MacOS/*; do
    if [ -f "$file" ] && [ ! -L "$file" ]; then set -- "$@" "$file"; fi
  done
  [ "$#" -gt 0 ] || return 1
  [ -n "$("$LSOF" -w -t -- "$@" 2>/dev/null)" ]
}
finish() { rm -f "$LOCK" "$MARKER" 2>/dev/null; }
# The request file holds the browser's own switches, one per line ("--user-data-dir=...", say), so the new app starts the way the old one was started.
# Only lines that are switches are passed; --restore-last-session is added here once.
open_app() {
  set --
  if [ -f "$MARKER" ]; then
    while IFS= read -r arg || [ -n "$arg" ]; do
      case "$arg" in
        --restore-last-session | --restore-last-session=*) ;;
        --?*) set -- "$@" "$arg" ;;
      esac
    done <"$MARKER"
  fi
  case "$MODE" in
    no-open) return 0 ;;
    test-open) "${CRESCENT_SWAP_TEST_OPEN:-true}" "$CURRENT" --restore-last-session "$@" >>"$LOG" 2>&1; return 0 ;;
  esac
  /usr/bin/open "$CURRENT" --args --restore-last-session "$@" >>"$LOG" 2>&1
}

log "waiting for process $PID to quit"
polls=0
while kill -0 "$PID" 2>/dev/null; do
  if [ ! -d "$STAGED" ]; then
    log "the staged bundle is gone: nothing to do"
    rm -f "$LOCK" 2>/dev/null
    exit 1
  fi
  polls=$((polls + 1))
  if [ "$polls" -gt 50 ]; then sleep 2; else sleep 0.2; fi
done
RELAUNCH=no
[ -e "$MARKER" ] && RELAUNCH=yes
log "the browser quit (relaunch: $RELAUNCH)"

# The quit browser's own processes outlive it for a moment: its crash reporter (chrome_crashpad_handler, in Contents/Frameworks) stays a few
# seconds after the browser has gone, and a helper may still be finishing. They ran from CURRENT before the quit; none of them is a launch since. They
# are waited for, a while. A launch since the quit (a click on the Dock, Chromium's own relaunch) shows as the app's executable running from
# CURRENT/Contents/MacOS: that ends the wait at once (below).
quiet=0
while running_from "$CURRENT/Contents" && ! running_from "$CURRENT/Contents/MacOS" && [ "$quiet" -lt "$QUIET_POLLS" ]; do
  sleep 0.2
  quiet=$((quiet + 1))
done

# From here a failure that changed nothing still opens the old app again when the person asked for a restart.
fail_unchanged() {
  log "$1: nothing changed"
  [ "$RELAUNCH" = yes ] && open_app
  finish
  exit 1
}

if [ ! -d "$STAGED" ] || [ ! -d "$CURRENT" ]; then fail_unchanged "the staged or the current bundle is missing"; fi
if [ -L "$STAGED" ] || [ -L "$CURRENT" ]; then fail_unchanged "a bundle is a symbolic link"; fi
if [ -e "$BACKUP" ]; then fail_unchanged "the backup path is in the way"; fi
case "$REQUIREMENT" in
  skip) ;;
  plain)
    /usr/bin/codesign --verify --deep --strict "$STAGED" >>"$LOG" 2>&1 || fail_unchanged "the staged bundle no longer verifies"
    ;;
  =*)
    /usr/bin/codesign --verify --deep --strict "-R$REQUIREMENT" "$STAGED" >>"$LOG" 2>&1 || fail_unchanged "the staged bundle no longer satisfies the release's requirement"
    ;;
  *) fail_unchanged "unknown requirement" ;;
esac
# A launch of the old app since the browser quit runs from CURRENT: moving it aside and deleting it would pull the files from under that
# browser. Leave the app as it is. The browser that runs now finds the update again and stages its own copy, so this one is removed (another
# helper waiting for that browser would race this one). The app is not opened: the person has it open already.
if running_from "$CURRENT/Contents/MacOS"; then
  log "the app was opened again from the current bundle: nothing changed, the browser that runs now downloads the update again"
  finish
  rm -rf "$STAGEDIR" 2>>"$LOG"
  exit 1
fi
# What still runs from CURRENT now is what the quit browser left (the wait above ran out): a rename does not disturb it, and the previous bundle is
# deleted only once nothing has its files open (below).
if running_from "$CURRENT/Contents"; then log "processes of the quit browser still run from the current bundle after the wait: swapping all the same"; fi
# Nothing may end the script between the two renames (it would leave nothing at CURRENT).
trap '' TERM HUP INT
if ! mv "$CURRENT" "$BACKUP" 2>>"$LOG"; then fail_unchanged "could not move the current bundle aside"; fi
if [ -e "$CURRENT" ]; then
  # Something appeared at the old path since: moving the staged bundle there would nest it inside.
  log "a bundle appeared at the app's path; the previous one is at $BACKUP"
  finish
  exit 2
fi
if ! mv "$STAGED" "$CURRENT" 2>>"$LOG"; then
  log "could not move the staged bundle in: putting the previous one back"
  if mv "$BACKUP" "$CURRENT" 2>>"$LOG"; then
    [ "$RELAUNCH" = yes ] && open_app
    finish
    exit 1
  fi
  log "COULD NOT PUT THE PREVIOUS BUNDLE BACK: it is at $BACKUP"
  finish
  exit 2
fi
trap - TERM HUP INT
log "swapped"

if [ "$RELAUNCH" = yes ]; then
  open_app
  if [ "$MODE" != no-open ]; then
    # The previous app stays until the new one has started and stayed up for a few seconds; if it does not start, it is put back.
    up=no
    waited=0
    while [ "$waited" -lt "$LAUNCH_POLLS" ]; do
      if running_from "$CURRENT/Contents/MacOS"; then up=yes; break; fi
      sleep 0.2
      waited=$((waited + 1))
    done
    if [ "$up" = yes ]; then
      sleep "$STAY_UP"
      running_from "$CURRENT/Contents/MacOS" || up=no
    fi
    if [ "$up" = no ]; then
      log "the new app did not start or did not stay up: putting the previous one back"
      if mv "$CURRENT" "$STAGEDIR/failed.app" 2>>"$LOG" && mv "$BACKUP" "$CURRENT" 2>>"$LOG"; then
        open_app
        finish
        exit 1
      fi
      log "COULD NOT PUT THE PREVIOUS BUNDLE BACK: it is at $BACKUP"
      finish
      exit 2
    fi
  fi
fi

# The previous bundle goes only when nothing runs from it (its helpers may outlive the main process for a moment).
waited=0
while bundle_in_use "$BACKUP" && [ "$waited" -lt "$BACKUP_POLLS" ]; do
  sleep 0.2
  waited=$((waited + 1))
done
if bundle_in_use "$BACKUP"; then
  log "a process still runs from the previous bundle: it stays at $BACKUP"
  finish
  exit 0
fi
rm -rf "$BACKUP" 2>>"$LOG"
finish
rmdir "$STAGEDIR" 2>/dev/null || rm -rf "$STAGEDIR" 2>>"$LOG"
log "removed the previous bundle"
# The helper's own folder (this script and its log) goes with a success; a failure leaves it for the log. Only a folder made for it is removed:
# on macOS base::CreateNewTempDirectory("CrescentSwap") names it <bundle id>.CrescentSwap.XXXXXX.
SELF_DIR=$(dirname "$0")
case "$(basename "$SELF_DIR")" in
  CrescentSwap*|*.CrescentSwap.*) [ "$(dirname "$LOG")" = "$SELF_DIR" ] && rm -rf "$SELF_DIR" 2>/dev/null ;;
esac
exit 0
