#!/bin/bash
# Drives the iPhone app on a Simulator one step at a time through an XCUITest runner (CrescentMobileUITests/ExploreUITests): for trying the app by hand, edge
# case by edge case, where a scripted test would only check what it was told to. (Device Hub, Xcode 27's Simulator window, does not accept clicks from
# automation tools, so this goes through XCUITest instead.)
#
#   explore.sh start <udid>          boot the runner on that Simulator (DD=<derived data> of a `build-for-testing`, default /tmp/duo-dd3)
#   explore.sh send '<json>'         one step; prints the result and leaves /tmp/explore/shot.png (and shot-small.png, 460 pt wide)
#   explore.sh stop                  ends the runner
#
# Steps (json): {"op":"launch","args":["-uitest-reset","-uitest-store-demo"],"orientation":"portrait"} | {"op":"tap","id":"newTabButton"} | {"op":"tap","label":"Page 3"}
#   | {"op":"tap","x":0.5,"y":0.9} (fractions of the window; add "points":true for points) | {"op":"long","id":"spacesButton","seconds":1.2} | {"op":"double",...}
#   | {"op":"drag","x1":0.9,"y1":0.5,"x2":0.3,"y2":0.5,"hold":1.0,"velocity":"slow","endHold":0.8} | {"op":"swipe","dir":"left"} | {"op":"type","text":"hello"} | {"op":"key","key":"l","mods":["cmd","shift"]}
#   (keys: letters, digits, escape return tab delete up down left right space) | {"op":"orient","to":"landscapeLeft"} (iPad) | {"op":"home"} | {"op":"activate"}
#   | {"op":"exists","id":"sidebarDrawer"} | {"op":"tree"} (-> /tmp/explore/tree.txt) | {"op":"shot"} | {"op":"sleep","seconds":2} | {"op":"terminate"}
#   Any step takes "settle": seconds to wait before the screenshot (default 1) and "noshot":true.
DIR=/tmp/explore
case "$1" in
start)
  UDID="$2"; mkdir -p $DIR; rm -rf /tmp/explore-result.xcresult; rm -f $DIR/ready $DIR/cmd.json $DIR/result.json $DIR/n
  cd "$(dirname "$0")/.." || exit 1
  TEST_RUNNER_EXPLORE=1 nohup xcodebuild test-without-building -project CrescentMobile.xcodeproj -scheme CrescentMobile -destination "id=$UDID" \
    -derivedDataPath "${DD:-/tmp/duo-dd3}" -resultBundlePath /tmp/explore-result.xcresult CODE_SIGN_IDENTITY=- CODE_SIGNING_REQUIRED=NO \
    -only-testing:CrescentMobileUITests/ExploreUITests/testDrive > $DIR/runner.log 2>&1 &
  for _ in $(seq 1 120); do [ -f $DIR/ready ] && { echo "runner ready on $UDID"; exit 0; }; sleep 1; done
  echo "runner did not start: see $DIR/runner.log"; exit 1 ;;
send)
  N=$(( $(cat $DIR/n 2>/dev/null || echo 0) + 1 )); echo $N > $DIR/n
  python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); d["n"]=int(sys.argv[2]); open(sys.argv[3],"w").write(json.dumps(d))' "$2" "$N" $DIR/cmd.tmp && mv $DIR/cmd.tmp $DIR/cmd.json
  for _ in $(seq 1 ${EXPLORE_TIMEOUT:-90}); do
    if [ -f $DIR/result.json ] && python3 -I -c 'import json,sys; sys.exit(0 if json.load(open(sys.argv[1])).get("n")==int(sys.argv[2]) else 1)' $DIR/result.json $N 2>/dev/null; then
      cat $DIR/result.json; echo
      [ -f $DIR/shot.png ] && magick $DIR/shot.png -auto-orient -resize ${EXPLORE_WIDTH:-460}x $DIR/shot-small.png
      exit 0
    fi; sleep 1
  done
  echo "no answer to step $N"; exit 1 ;;
stop)
  "$0" send '{"op":"quit"}' >/dev/null 2>&1; echo stopped ;;
*) sed -n 2,16p "$0" ;;
esac
