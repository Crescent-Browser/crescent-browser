# Device test rig: the real iPhone against a Hub we control

Test tooling, never shipped. It exists so the phone's sync can be tested on a **real iPhone** (Local Network permission, Wi-Fi, airplane mode, a cable,
the Secure Enclave) against the desktop's own Hub code, with the Hub's behaviour under our control (stop it, freeze it, switch its Bonjour broadcast, wipe it). Saved on
2026-11-27 so the next round does not start from scratch.

The Hub is `crescent_dev_hub` (`native/core/sync/tools/dev_hub.cc`): the same `HubServer` the browser embeds (`DesktopHub`), run headless from a terminal.
**Anything this rig shows is the sync core's behaviour, not the browser's**: the browser adds the Settings card, the publisher that turns browser state into
tree commands, the apply side, Bonjour and the local-network listener rules (`docs/implementation-status.md`, "Phone sync"). A round against the real
browser ([`../../docs/device-test-plan.md`](../../docs/device-test-plan.md)) still has to be run on top of this.

| Piece | What it is for |
| --- | --- |
| `../dev-hub-test.sh` | Automatic, Simulator only: the app's real sync path and the pairing screens against a Hub on this computer's LAN address. Fast; no phone. |
| `rig.py` | The real-phone rig: the Hub plus a control page (`http://127.0.0.1:8799/`, this computer only) to stop, start, freeze, toggle Bonjour, approve a pairing, delete one snapshot file. |
| `seed-hub/` | A Swift tool that pairs a fake phone and publishes snapshots (sealed, uploaded, a pin each) the way the desktop will, so the phone has something to read before the desktop publishes. |
| `cable-watch.py` | A page on `127.0.0.1:8798`: is the iPhone's USB cable (a network link to this computer) plugged in right now? It watches `en12`; set `CRESCENT_CABLE_IF` if the cable shows up as another interface. |
| `../test-server.py` | The local web pages the UI tests load (port 8765). Not part of the Hub rig. |

## Build the Hub

```sh
cmake -S native/core/sync -B build/sync -G Ninja -DCMAKE_BUILD_TYPE=Release   # OpenSSL 3, ninja
ninja -C build/sync crescent_dev_hub
# or point CRESCENT_SYNC_BUILD at another build directory
```

Rebuild after every pull that touches `native/core/sync`: a Hub older than the phone fails in ways that look like phone bugs (the `/v2/blobs` listing was
rejected by desktops before #141).

## Run the rig

```sh
python3 -I ios/Tools/device-rig/rig.py <host-ip> <hub-port>
python3 -I ios/Tools/device-rig/rig.py "$(ipconfig getifaddr en0)" 8788      # this computer's Wi-Fi address, the Hub on port 8788
```

`<host-ip>` is this computer's address as the phone reaches it. The Hub writes it, with its port, into the pairing code's route (`--host`), and with Bonjour off that route is all
the phone has: **a loopback address here makes a phone pairing impossible**.

- Everything lives in `$CRESCENT_RIG_DIR` (default `/tmp/crescent-rig`): `state/` (the Hub's vault, device key and sealed files), `in` (commands to the Hub),
  `hub.log`, `gone-hash` (the sealed file the "delete" button removes). **`rm -rf` that directory for a clean slate.**
- **The Hub listens on every interface of this computer** (`dev_hub.cc` binds 0.0.0.0 whatever `--host` says; `--host` only chooses the address written into the pairing code).
  Every request is signed and answered only to a paired device, but it is not loopback-only: run it on a network you trust. The phone finds the Hub through the pairing code's
  address or, with Bonjour on, by `_crescent-hub._tcp`. "Bonjour OFF" on the control page restarts the Hub with `--no-bonjour`.
- Start it with `run_in_background` (a plain `&` dies when the tool call ends). A plain `kill -TERM` (and the end of a background task) stops the rig **and** the Hub, its `tail -f` and its
  `dns-sd`. A `kill -9`, or `launchctl remove` of a launchd job, leaves them: the Hub's process group is in `$CRESCENT_RIG_DIR/hub.pgid` (`kill -TERM -$(cat $CRESCENT_RIG_DIR/hub.pgid)`).
  Starting a second rig on a port that is in use refuses and says so; an orphaned Hub's `tail` would otherwise follow a file the new rig has emptied and take its commands.
- The control page refreshes every 3 s and shows the last Hub lines and when a device connects from another address. It refuses requests from another site (the `Origin` and `Host`
  headers are checked): it can approve a pairing.
- **Freeze** stops only this rig's Hub (its state directory is in the match), so a Simulator run of `dev-hub-test.sh` or a second Hub is not frozen with it.

### Slowing the link

Nothing in this rig can sit between the phone and the Hub: the Hub puts its own address and port in the pairing code and advertises its own port over Bonjour. Earlier rounds ran a
throttling proxy in front of the Hub, but from the code the phone's route did not go through it, so **the "~1 MB/s" timings of those rounds cannot be confirmed**. To slow a phone, use the
phone's own **Settings › Developer › Network Link Conditioner** (not tried here), or a `dnctl`/`pfctl` rule on this computer (needs sudo). Check the transfer's real duration before relying on
progress-and-Cancel results.

### The Hub's commands (type them into `$CRESCENT_RIG_DIR/in`, one per line)

`y` / `n` (the waiting pairing request), `pair` (a new code), `pin <url> [title]`, `snooze <pin id prefix> <minutes>`, `wake <pin id prefix>`, `tree`, `status`,
`revoke <device id prefix>`, `quit`. Answers go to `hub.log`. Flags worth knowing: `--auto-approve` (no `y` needed; for scripts), `--no-bonjour`, `--port 0`
(a free port; the log says which).

## Pair the phone

**Since 2026-12-02 the app has no pairing screen** (no QR code, no typed code): a phone pairs only through the Crescent account, with Crescent
Browser on the computer signed in to the same account. This Hub cannot answer account link requests, so a real phone can no longer be paired
with it; the steps below are kept for the record of the 2026-11-24/25 rounds, and the package's `DevHubIntegrationTests` still pair a test
phone with it directly.

1. Read the code from `hub.log`: `crescent-pair://v2?d=…`. It is valid **10 minutes**, for **one** device. `pair` makes another.
2. A QR for the phone's camera: render the text with CoreImage `CIQRCodeGenerator` and open the PNG (a ten-line swift script; the phone also accepts the typed text).
3. The phone shows a six-digit check number; the Hub prints `PAIRING REQUEST` with its own. **Only when they match**, send `y`.
4. A new vault prints its **Recovery Kit once** in the log. It is a test vault; do not reuse the kit for anything.

## Seed snapshots

The phone's "read from your computer" paths need snapshots on the Hub that it has **never opened** (an opened one is kept on the phone and loads offline, so
it proves nothing the second time). Seed fresh ones before every round.

```sh
( cd ios/Tools/device-rig/seed-hub && swift build -c release )
# the Hub needs a Space first: echo "pin https://example.com/ Example" >> $CRESCENT_RIG_DIR/in
ios/Tools/device-rig/seed-hub/.build/release/seed-hub --code <crescent-pair://…> [--batch2|--batch3|…]      # then send y to the Hub within ~30 s (the tool waits 30 s for it)
```

- Default batch: a small article, a 1.3 MB one with big pictures, a Reader copy. `--batch2` adds a ~9 MB "Cancel test" (twenty photographs) plus spares, for a
  load that lasts long enough to cancel on a slowed link (see above). `--batch3`…`--batch7` are small named sets used in the network rounds (look at `main.swift`).
- **At most 9 pins per run**: the position keys are `zz1`…`zz9`; a tenth (`zz10`) is refused.
- The tool is a fake phone: each run pairs another device with the Hub, so the Hub's member list grows (the old test Hub had 12 members after a week). Wipe the
  state when the list gets long.

## Look inside a Hub without touching it

Copy `state.json` and `device.key` to a scratch directory and open the copy (the Hub still listens on every interface, but only for the few seconds this takes, and it is a copy):

```sh
W=/tmp/hub-inspect; mkdir -p $W/state; cp $CRESCENT_RIG_DIR/state/{state.json,device.key} $W/state/; : > $W/in
( tail -n +1 -f $W/in | build/sync/crescent_dev_hub --state $W/state --host 127.0.0.1 --port 0 --no-bonjour > $W/log 2>&1 & )
sleep 3; printf 'status\ntree\nquit\n' >> $W/in; sleep 3; cat $W/log; pkill -f "tail -n +1 -f $W/in"
```

## Put a build on the phone

Per worktree: `printf 'DEVELOPMENT_TEAM = RKS6P2346W\n' > ios/Config/Local.xcconfig` (git-ignored; the Crescent team only, never another team Xcode lists), then
`cd ios && xcodegen generate`, then:

```sh
xcodebuild -project CrescentMobile.xcodeproj -scheme CrescentMobile -configuration Debug -destination id=<UDID> -derivedDataPath /tmp/crescent-dev-device \
  -allowProvisioningUpdates -allowProvisioningDeviceRegistration build
xcrun devicectl device install app --device <UDID> /tmp/crescent-dev-device/Build/Products/Debug-iphoneos/Crescent.app
xcrun devicectl device process launch --device <UDID> --terminate-existing com.crescentbrowser.ios
```

Installing over keeps the pairing and the data. Launching fails on a locked phone: unlock it and launch again. No one can see a physical phone's screen from here: the
person holding it reports what they see (Simulator screens can be shot; a phone's cannot).

**Debug builds write `net-diag.log`** (what every sync pass tried: the interfaces, which addresses raced, what answered, how a Snapshot load ended). Read it before guessing:

```sh
xcrun devicectl device copy from --device <UDID> --domain-type appDataContainer --domain-identifier com.crescentbrowser.ios \
  --source "Library/Application Support/net-diag.log" --destination /tmp/net-diag.log
```

Lines: `path:` (status, interfaces, kind), `pass:` (addresses raced, result, seconds), `load <id>:` (how a Snapshot load ended), `access:`, `watch:`. A missing file means
the installed build was never opened.

## Traps (each cost a round)

- **The USB cable is a network path.** Plugged in, the phone has a link-local interface to this computer (`en12`, 169.254.x.x here) and the Hub's Bonjour
  advertisement resolves to it, so the phone syncs over the cable. Airplane mode and Wi-Fi off do **not** cut it. Unplug for airplane, Wi-Fi-off, Hub-off and
  Local Network tests; plug in only to read the log or install. `cable-watch.py` shows which it is. (2026-11-27: a "Wi-Fi off loaded on 4G" result was the cable.)
- **Fresh snapshots every round** (above). A snapshot the phone has opened is kept and loads offline.
- **A Hub older than the phone** or a stale build of the Hub: rebuild it from main first.
- **A frozen Hub** (`SIGSTOP`) accepts connections but never answers: that is the Cancel test, and it must be un-frozen (`SIGCONT`) or stopped, never left.
- **Local Network permission is asked of the phone, not the Mac** ("macOS asks the phone, not this machine"). iOS silently denies the prompt in the background, so
  discovery starts from the foreground pairing screen. After a denial, the only way back is Settings › Privacy › Local Network.
- **The sync back-off** makes a retest look like a hang (`SyncEngine.swift`): opening the app, a network change and **Sync now** try at once. The 15 s poll waits at most **30 s** after
  failures; the background refresh and a pass the tab bridge asks for wait up to **5 minutes** (2 s doubling). After a failure, use Sync now, or read `net-diag.log` to see what it tried.
- **UI tests silently skip** when `test-server.py 8765` is down (it dies with its background task): check `curl -s -o /dev/null -w '%{http_code}' http://127.0.0.1:8765` first, and compare
  "Executed N tests" with the number you meant to run.
- **`pkill -f` patterns match more than you mean**: the Hub's `tail -f` has the state directory in its command line, and a scratch directory name can match the
  tool that is inspecting it.

## What was tested with it (2026-11-24 … 2026-11-27, iPhone 12 Pro Max, iOS 27.0.1, against `crescent_dev_hub`)

- Pairing by QR with the check number; the phone's pins and Spaces reaching the Hub and the Hub's reaching the phone; Remind me (snooze) both ways.
- **Found on the device and fixed:** failed first loads left blank tabs (#118: an error screen and retries); nothing polled while the app was open (#118,
  `ForegroundPoller` every 15 s); a snapshot found the computer slowly after airplane mode or a Hub restart (#151: now all known addresses are raced with a signed
  `GET /v2/ops?after=9007199254740991&limit=1`, a 3 s window plus 4 s grace only when nothing answered, Bonjour joining after 0.5 s).
- **Snapshots from the computer** were exercised in many rounds (a ~9 MB one with progress and Cancel on what was meant to be a ~1 MB/s link: see "Slowing the link"; "File gone", the sealed file deleted from the Hub; offline reads of a
  kept one). Their outcomes are in the PR threads (#139, #142, #143, #151), not recorded here: re-run them before relying on them.
- **Six network tests, all passed on 2026-11-27** (cable unplugged): airplane mode (twice), computer off (short and long), Wi-Fi off ("Join the same Wi-Fi as your
  computer"), Local Network off.
- Not covered by this rig: the real browser as the Hub, a second paired phone, iOS 17 / 18.x (no runtime for Simulators; no such phone), cellular-only with a
  Crescent Cloud route (not shipped), the same-account link (`ios/Tools/account-signin-test.mjs` covers it on the Simulator).
