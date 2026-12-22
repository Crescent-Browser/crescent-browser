#!/bin/zsh
# launch.sh <app dir with CrescentQA.app> <profile name> <cdp port> <favorites> <pin urls, comma separated> [extra args...]
# Fresh profile under $QA_PROFILES (default ~/crescent-qa/favdot-profiles); hosts of the echo server are mapped to it.
APPDIR=$1; NAME=$2; PORT=$3; FAV=$4; URLS=$5; shift 5
P=${QA_PROFILES:-$HOME/crescent-qa/favdot-profiles}/$NAME; rm -rf $P; mkdir -p $P
if [[ -n "$PREFS" ]]; then mkdir -p $P/Default; printf '%s' "$PREFS" > $P/Default/Preferences; elif [[ -n "$THEME" ]]; then mkdir -p $P/Default; printf '{"crescent":{"theme":{"id":"%s"%s}}}' "$THEME" "${THEME_OPTIONS:-}" > $P/Default/Preferences; fi
RULES="MAP mail.google.com 127.0.0.1:8443, MAP calendar.google.com 127.0.0.1:8443, MAP github.com 127.0.0.1:8443, MAP outlook.office.com 127.0.0.1:8443, MAP www.notion.so 127.0.0.1:8443, MAP linear.app 127.0.0.1:8443, MAP www.figma.com 127.0.0.1:8443, MAP news.example 127.0.0.1:8443, MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost"
# Offline by default: every other name is not found. NOMAP=1 goes to the real network (public, signed-out pages only).
EXTRA=("--host-resolver-rules=${RULES}" --ignore-certificate-errors)
[[ -n "$NOMAP" ]] && EXTRA=()
env -i HOME=$HOME USER=$USER LOGNAME=$USER SHELL=/bin/zsh PATH=/usr/bin:/bin:/usr/sbin:/sbin TMPDIR="$TMPDIR" LANG=en_US.UTF-8 /usr/bin/open -g -n $APPDIR/CrescentQA.app --args --user-data-dir=$P --use-mock-keychain --disable-features=MacAppCodeSignClone --no-first-run --no-default-browser-check --remote-debugging-port=$PORT --remote-debugging-address=127.0.0.1 "${EXTRA[@]}" --crescent-sidebar-bench=spaces=1,pins=40,folders=1,today=3,favorites=$FAV,collapsed=1 --crescent-qa-pin-urls=$URLS "$@"
for i in {1..120}; do curl -s -m 1 http://127.0.0.1:$PORT/json/list >/dev/null && break; sleep 0.5; done
curl -s http://127.0.0.1:$PORT/json/list | python3 -c 'import json,sys; [print(t["type"],t["url"][:80]) for t in json.load(sys.stdin)]'
pgrep -f "user-data-dir=$P" | head -1
