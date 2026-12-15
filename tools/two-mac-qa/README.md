# Two-Mac Hub setup QA helpers

Small scripts for the test in [docs/qa/two-mac-hub-setup.md](../../docs/qa/two-mac-hub-setup.md). They hold no host names, addresses, accounts or paths of anyone's:
those come from arguments or environment variables.

| Script | What it does |
| --- | --- |
| `launch.sh [--new] <profile-dir> <port>` | Starts or restarts a dev build on a disposable test Profile with `--remote-debugging-port` bound to 127.0.0.1. A restart quits only a browser running on that same Profile directory, never another Crescent. Needs `CRESCENT_ACCOUNTS_ORIGIN` (a development service; production is refused); `CRESCENT_APP` is optional. |
| `cdp.mjs <port> eval '<js>' \| shot <png> \| state \| targets` | Runs JavaScript in, or takes a screenshot of, the Welcome **window** (the page whose address is exactly `chrome://crescent-welcome/`) of the browser listening on that port. `state` prints the step, title, status line and which Hub buttons are showing (`state.js`); `targets` lists every page. It never opens Welcome (no `createTarget`; an `eval` that navigates there is refused): Welcome is a window of its own, and the app moves a Welcome tab out of a browser window. |
| `reopen-welcome.sh <profile-dir> <port>` | Brings Welcome back on a test Profile the app's own way: quits that Profile's browser, sets Local State `crescent.first_run_pending=true` and `browser.first_run_finished=false`, relaunches it (`launch.sh`), and the app resumes setup in its own window. |
| `remote.sh <port> state \| eval '<js>' \| shot <name> <dir>` | The same for the other Mac over ssh (`MINI_HOST`); `shot` copies the picture back here. |
| `prefs.py <profile-dir>` | Prints the non-secret `crescent.*` preferences of a test Profile (secret-looking keys are skipped). For a move of the Hub (scenario K) it shows `crescent.hub_move` (the state, the move id, the peer's name), `crescent.hub_owner` and `crescent.account_replicas`: poll it to cut a browser at a named state (`state` is `waiting`, `staged`, `accepted`, `offered`, `moved`, …). |

Node 22+ (global `WebSocket` and `fetch`) and Python 3 are enough; nothing is installed. The debugging port is a way into the browser's pages, so it is only ever bound to 127.0.0.1 and only
used with test Profiles on development accounts. Settings is native views, not a page: these scripts cannot see it.

**Welcome is a window, never a tab.** Do not open `chrome://crescent-welcome/` with `Target.createTarget`, `Page.navigate` on a tab, `window.open` or the address bar: on a Profile that finished first run it would show setup inside the browser window, and the app now moves such a tab out (to the setup window, or to a new tab page if it was the window's only tab). Use `reopen-welcome.sh`. Getting Started (`/guide`) and the practice page are ordinary tabs.

**Screenshots on the other Mac.** Plain `screencapture` over ssh does not work there (no window-server session). Window pictures work through that Mac's cua-driver: `~/.local/bin/cua-driver call get_window_state '{"pid":…,"window_id":…,"screenshot_out_file":"/tmp/…/shot-07.png"}'`, with a **new file name for every shot**. Clicks go through `run_script` in one call, because snapshot element tokens do not survive between separate `call`s.
