#!/bin/sh
# Runs the iOS app's real sync path (DevHubSimulatorTests, then finding the Hub by Bonjour) against crescent_dev_hub, the desktop's headless Hub,
# on this computer. (The phone has no pairing screen any more: it pairs through the Crescent account; ios/Tools/account-signin-test.mjs covers that.)
#
#   sh ios/Tools/dev-hub-test.sh [Simulator name]        (default: Crescent iPhone 12 Pro Max)
#
# Builds the Hub if needed (cmake, ninja, OpenSSL 3) and starts it on this Mac's LAN address (so the Simulator's traffic crosses App
# Transport Security like a real phone's would; 127.0.0.1 if there is none). Commands reach the Hub through a file it follows, never a FIFO,
# so nothing can block when the Hub has gone. Every child process is tracked and ended on exit.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SIM=${1:-Crescent iPhone 12 Pro Max}
WORK=$(mktemp -d /tmp/crescent-devhub-test.XXXXXX)
BUILD=${CRESCENT_SYNC_BUILD:-$ROOT/build/sync}
PIDS=""
track() { PIDS="$PIDS $1"; }
cleanup() {
  for pid in $PIDS; do kill "$pid" 2>/dev/null || true; done
  # the Hubs' input followers have this directory in their command line
  pkill -f "$WORK" 2>/dev/null || true
}
trap cleanup EXIT INT TERM
if [ ! -x "$BUILD/crescent_dev_hub" ]; then
  cmake -S "$ROOT/native/core/sync" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
  ninja -C "$BUILD" crescent_dev_hub >/dev/null
fi
HOST=$(ipconfig getifaddr en0 2>/dev/null || true)
[ -n "$HOST" ] || HOST=127.0.0.1

# start_hub NAME [extra hub args]: a Hub following $WORK/NAME.in, logging to $WORK/NAME.log
start_hub() {
  name=$1; shift
  : > "$WORK/$name.in"
  mdns=--no-bonjour
  for arg in "$@"; do [ "$arg" = --bonjour ] && mdns=""; done
  tail -n +1 -f "$WORK/$name.in" 2>/dev/null | "$BUILD/crescent_dev_hub" --state "$WORK/$name.state" --host "$HOST" --port 0 $mdns $(for a in "$@"; do [ "$a" = --bonjour ] || printf '%s\n' "$a"; done) > "$WORK/$name.log" 2>&1 &
  track $!
  i=0; until grep -q "PAIRING CODE" "$WORK/$name.log" 2>/dev/null; do
    i=$((i+1)); [ $i -lt 100 ] || { echo "the Hub $name did not start"; cat "$WORK/$name.log"; exit 1; }; sleep 0.1
  done
}
code_of() { sed -n 's/.*\(crescent-pair:\/\/v2?d=[A-Za-z0-9_-]*\).*/\1/p' "$WORK/$1.log" | head -1; }
send() { echo "$2" >> "$WORK/$1.in"; }

start_hub one --auto-approve
CODE=$(code_of one)
send one "pin https://example.com/ Example"
sleep 1
echo "Hub on $HOST; pairing code in the test environment"
cd "$ROOT/ios"
xcodegen generate >/dev/null
TEST_RUNNER_CRESCENT_DEVHUB_CODE="$CODE" TEST_RUNNER_CRESCENT_DEVHUB_PIN="https://example.com/" \
  xcodebuild -project CrescentMobile.xcodeproj -scheme CrescentMobile -destination "platform=iOS Simulator,name=$SIM" \
  test -only-testing:CrescentMobileTests/DevHubSimulatorTests CODE_SIGN_IDENTITY=- CODE_SIGNING_REQUIRED=NO > "$WORK/xcodebuild.log" 2>&1 || { tail -30 "$WORK/xcodebuild.log"; echo "TEST FAILED (logs in $WORK)"; trap - EXIT; cleanup; exit 1; }
grep -E "Executed [0-9]+ test" "$WORK/xcodebuild.log" | tail -1
send one tree; sleep 1
if grep -q "https://example.org/pinned-on-the-phone" "$WORK/one.log"; then echo "OK: the phone's pin is in the Hub's tree"; else echo "FAIL: the Hub's tree has no pin from the phone"; tail -20 "$WORK/one.log"; exit 1; fi

# Bonjour: a Hub that advertises itself, found by the phone's own browser from the Simulator, from nothing but what its pairing code names.
start_hub three --bonjour
CODE3=$(code_of three)
cd "$ROOT/ios"
TEST_RUNNER_CRESCENT_DEVHUB_BONJOUR_CODE="$CODE3" \
  xcodebuild -project CrescentMobile.xcodeproj -scheme CrescentMobile -destination "platform=iOS Simulator,name=$SIM" \
  test -only-testing:CrescentMobileTests/DevHubSimulatorTests/testFindsTheDevHubByBonjour CODE_SIGN_IDENTITY=- CODE_SIGNING_REQUIRED=NO > "$WORK/bonjour.log" 2>&1 || { tail -30 "$WORK/bonjour.log"; echo "BONJOUR TEST FAILED (logs in $WORK)"; trap - EXIT; cleanup; exit 1; }
grep -E "Executed [0-9]+ test" "$WORK/bonjour.log" | tail -1
echo "OK: the Hub's Bonjour advertisement was found and resolved"

rm -rf "$WORK"
