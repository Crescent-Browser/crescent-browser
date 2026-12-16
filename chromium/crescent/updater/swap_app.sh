#!/bin/sh
# Copyright 2026 Crescent Authors. MIT License.
# Puts a staged copy of the app in place of the running one after the running one has quit, then opens it
# (docs/plans/in-app-updater.md, "Restart to update"). The browser starts this detached, then quits normally.
#
#   swap_app.sh PID CURRENT STAGED BACKUP LOG [no-open]
#
# PID      the browser's process id: nothing moves until it is gone (at most 120 seconds, then the update is left staged)
# CURRENT  the app bundle that was running, for example /Applications/Crescent Browser.app
# STAGED   the verified new bundle, on the same volume as CURRENT
# BACKUP   where CURRENT goes meanwhile: a path that does not exist yet, on the same volume
# LOG      a file this script appends its steps to
# no-open  swap, but do not open the app (the tests)
#
# Exit 0: the new app is in place (and opened). 1: nothing was changed, or CURRENT was put back. 2: it could not even put CURRENT back
# (the log names both bundles; the running app's bundle is at BACKUP).
PID="$1"; CURRENT="$2"; STAGED="$3"; BACKUP="$4"; LOG="$5"; OPEN_APP="${6:-open}"

log() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$1" >>"$LOG" 2>/dev/null; }
open_current() { [ "$OPEN_APP" = "no-open" ] || /usr/bin/open "$CURRENT" >>"$LOG" 2>&1; }

if [ -z "$PID" ] || [ -z "$CURRENT" ] || [ -z "$STAGED" ] || [ -z "$BACKUP" ] || [ -z "$LOG" ]; then
  echo "usage: swap_app.sh PID CURRENT STAGED BACKUP LOG [no-open]" >&2
  exit 1
fi
log "waiting for process $PID to quit"
waited=0
while kill -0 "$PID" 2>/dev/null; do
  waited=$((waited + 1))
  if [ "$waited" -gt 600 ]; then
    log "the browser did not quit within 120 seconds: leaving the update staged"
    exit 1
  fi
  sleep 0.2
done
if [ ! -d "$STAGED" ] || [ ! -d "$CURRENT" ]; then
  log "the staged or the current bundle is missing: nothing changed"
  open_current
  exit 1
fi
if [ -e "$BACKUP" ]; then
  log "the backup path is in the way: nothing changed"
  open_current
  exit 1
fi
if ! mv "$CURRENT" "$BACKUP" 2>>"$LOG"; then
  log "could not move the current bundle aside: nothing changed"
  open_current
  exit 1
fi
if mv "$STAGED" "$CURRENT" 2>>"$LOG"; then
  log "swapped; opening the new bundle"
  open_current
  rm -rf "$BACKUP" 2>>"$LOG"
  log "removed the previous bundle"
  exit 0
fi
log "could not move the staged bundle in: putting the previous one back"
if mv "$BACKUP" "$CURRENT" 2>>"$LOG"; then
  open_current
  exit 1
fi
log "COULD NOT PUT THE PREVIOUS BUNDLE BACK: it is at $BACKUP"
exit 2
