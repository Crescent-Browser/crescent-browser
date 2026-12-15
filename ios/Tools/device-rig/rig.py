#!/usr/bin/env python3
# Test-only rig for the real iPhone (never shipped; see README.md in this directory). Runs the desktop's headless Hub (crescent_dev_hub) and a control page on
# 127.0.0.1:8799 to stop it, start it, freeze it (it accepts connections and never answers), turn its Bonjour broadcast on or off, approve a waiting pairing request
# and delete one snapshot's file.
#
#   python3 -I ios/Tools/device-rig/rig.py <host-ip> <hub-port>
#   e.g. python3 -I ios/Tools/device-rig/rig.py "$(ipconfig getifaddr en0)" 8788
#
# <host-ip> is this computer's address as the phone reaches it: the Hub puts it, with its port, in the pairing code's route (`--host`), and with Bonjour off that
# route is all the phone has. The Hub always listens on EVERY interface of this computer (every request is signed and answered only to a paired device, but it is
# not loopback-only): run it on a network you trust.
#
# Everything lives under one directory ($CRESCENT_RIG_DIR, default /tmp/crescent-rig): state/ (the Hub's vault: remove the directory for a clean slate), in (commands for
# the Hub), hub.log, hub.pgid (the Hub's process group, for a Hub a killed rig left behind), gone-hash (the hash of the sealed file the "delete" button removes).
# The Hub binary is $CRESCENT_SYNC_BUILD/crescent_dev_hub (default build/sync under the repository; see dev-hub-test.sh).
import asyncio, os, signal, socket, subprocess, sys, time
if len(sys.argv) != 3: sys.exit("usage: rig.py <host-ip> <hub-port>   (see the comment at the top of this file)")
HOST, HUB_PORT = sys.argv[1], int(sys.argv[2])
CONTROL_PORT = 8799
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
HUB = os.path.join(os.environ.get("CRESCENT_SYNC_BUILD", os.path.join(ROOT, "build", "sync")), "crescent_dev_hub")
RIG = os.environ.get("CRESCENT_RIG_DIR", "/tmp/crescent-rig")
STATE, INFILE, LOG, PGID = RIG + "/state", RIG + "/in", RIG + "/hub.log", RIG + "/hub.pgid"
os.makedirs(STATE, exist_ok=True)
if not os.access(HUB, os.X_OK): sys.exit(f"no Hub at {HUB}: build it (cmake -S native/core/sync -B build/sync -G Ninja && ninja -C build/sync crescent_dev_hub) or set CRESCENT_SYNC_BUILD")
def port_in_use():
    with socket.socket() as s:
        s.settimeout(1)
        return s.connect_ex(("127.0.0.1", HUB_PORT)) == 0
if port_in_use():
    left = open(PGID).read().strip() if os.path.exists(PGID) else None
    sys.exit(f"something already listens on port {HUB_PORT}" + (f" (a Hub a rig left behind? its process group is {left}: `kill -TERM -{left}`)" if left else ""))
def gone():
    try: return STATE + "/files/" + open(RIG + "/gone-hash").read().strip()
    except Exception: return STATE + "/files/no-file-chosen (write a hash into " + RIG + "/gone-hash)"
S = {"hub": None, "wifi": True, "note": ""}
EVENTS = []
def event(text):
    line = time.strftime("%H:%M:%S ") + text
    EVENTS.append(line); del EVENTS[:-14]
    print(line, flush=True)

async def watch_connections():
    seen = set()
    while True:
        try:
            out = subprocess.run(["netstat", "-an", "-p", "tcp"], capture_output=True, text=True, timeout=5).stdout
            now = set()
            for l in out.splitlines():
                f = l.split()
                if len(f) >= 6 and f[5] == "ESTABLISHED" and f[3].endswith("." + str(HUB_PORT)):
                    now.add(f[4].rsplit(".", 1)[0])
            for remote in sorted(now - seen):
                if not remote.startswith("127."): event(f"a device connected to the Hub from {remote}")
            seen = now
        except Exception: pass
        await asyncio.sleep(1)

def start_hub():
    stop_hub()
    open(INFILE, "w").close()
    flags = "" if S["wifi"] else "--no-bonjour"
    S["hub"] = subprocess.Popen(
        ["/bin/sh", "-c", f"tail -f '{INFILE}' | '{HUB}' --state '{STATE}' --host '{HOST}' --port {HUB_PORT} {flags} > '{LOG}' 2>&1"],
        start_new_session=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    open(PGID, "w").write(str(S["hub"].pid))          # (the shell leads a new process group: the Hub, its tail and its dns-sd are in it)
def stop_hub():
    freeze(False)
    p = S["hub"]
    if p is not None:
        try: os.killpg(p.pid, signal.SIGTERM)
        except ProcessLookupError: pass
        try: p.wait(timeout=3)
        except Exception: pass
        S["hub"] = None
        time.sleep(0.5)
    try: os.remove(PGID)
    except FileNotFoundError: pass
def freeze(on):
    # only THIS rig's Hub: the pattern names its state directory (another Hub, a Simulator run of dev-hub-test.sh, an inspection copy has its own)
    subprocess.run(["pkill", "-STOP" if on else "-CONT", "-f", f"crescent_dev_hub --state {STATE} "])
def send(line):
    with open(INFILE, "a") as f: f.write(line + "\n")

def recent():
    try:
        with open(LOG, errors="replace") as f: lines = f.readlines()[-300:]
    except Exception: return ""
    keep = [l.strip() for l in lines if "journal" not in l and "desktop tree changed" not in l and "PAIRING CODE" not in l and "install qrencode" not in l and "Commands:" not in l]
    return "\n".join(x[:160] for x in keep[-10:]).replace("&", "&amp;").replace("<", "&lt;")

def button(path, label): return f'<form method=post action={path}><button>{label}</button></form>'
PAGE = """<html><meta name=viewport content="width=device-width"><meta http-equiv=refresh content=3>
<style>body{{font:18px -apple-system;margin:30px}}button{{font-size:20px;padding:12px;margin:6px 0;width:100%;max-width:520px}}pre{{background:#eee;padding:10px;font-size:13px;white-space:pre-wrap}}</style><body>
<h2>Crescent test Hub</h2>
<p>The Hub is <b>{up}</b>, on {host}:{port}. Bonjour (the phone can find it on the Wi-Fi by itself) is <b>{wifi}</b>.{note}</p>
{b_wifi}{b_stop}{b_start}{b_freeze}{b_unfreeze}{b_approve}{b_delete}
<p>What happened (newest last):</p><pre>{events}</pre><p>What the Hub says:</p><pre>{log}</pre></body></html>"""

def trusted(headers):
    # the page changes what the Hub does (it can approve a pairing): refuse another site's form post and a rebinding name
    if headers.get("host", "") not in (f"127.0.0.1:{CONTROL_PORT}", f"localhost:{CONTROL_PORT}"): return False
    return headers.get("origin") in (None, f"http://127.0.0.1:{CONTROL_PORT}", f"http://localhost:{CONTROL_PORT}")

async def control(r, w):
    try:
        line = (await r.readline()).decode()
        headers = {}
        while True:
            h = (await r.readline()).decode()
            if h in ("\r\n", "\n", ""): break
            if ":" in h: k, v = h.split(":", 1); headers[k.strip().lower()] = v.strip()
        path = line.split(" ")[1] if " " in line else "/"
        if not trusted(headers):
            w.write(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
        elif line.startswith("POST"):
            if path == "/stop": stop_hub(); S["note"] = " Stopped."
            elif path == "/start": start_hub(); S["note"] = " Started."
            elif path == "/wifi":
                S["wifi"] = not S["wifi"]
                if S["hub"] is not None: start_hub()
                S["note"] = " Bonjour is now " + ("on." if S["wifi"] else "off (the pairing code's address is the only way to the Hub).")
            elif path == "/freeze": freeze(True); S["note"] = " Frozen: the Hub accepts connections but does not answer."
            elif path == "/unfreeze": freeze(False); S["note"] = " Unfrozen."
            elif path == "/approve": send("y"); S["note"] = " Approved the waiting pairing request."
            elif path == "/delete":
                try: os.remove(gone()); S["note"] = " The file is deleted."
                except FileNotFoundError: S["note"] = " (That file was already gone.)"
            event("you pressed " + path.strip("/"))
            w.write(b"HTTP/1.1 303 See Other\r\nLocation: /\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
        else:
            up = "running" if S["hub"] is not None else "STOPPED"
            body = PAGE.format(up=up, host=HOST, port=HUB_PORT, wifi="ON" if S["wifi"] else "OFF", note=S["note"], log=recent(), events="\n".join(EVENTS[-8:]).replace("&", "&amp;").replace("<", "&lt;"),
                b_wifi=button("/wifi", "Turn Bonjour " + ("OFF" if S["wifi"] else "ON")),
                b_stop=button("/stop", "Stop Hub"), b_start=button("/start", "Start Hub"),
                b_freeze=button("/freeze", "Freeze Hub (it stops answering, for the Cancel test)"), b_unfreeze=button("/unfreeze", "Unfreeze Hub"),
                b_approve=button("/approve", "Approve the phone's pairing request (after the numbers match)"),
                b_delete=button("/delete", "Delete the File-gone snapshot's file")).encode()
            w.write(b"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n" % len(body) + body)
        await w.drain()
    except Exception: pass
    finally: w.close()

async def main():
    start_hub()
    asyncio.get_event_loop().create_task(watch_connections())
    ctl = await asyncio.start_server(control, "127.0.0.1", CONTROL_PORT)
    print(f"rig up: Hub on {HOST}:{HUB_PORT} (every interface); control http://127.0.0.1:{CONTROL_PORT}/; everything in {RIG}", flush=True)
    async with ctl: await ctl.serve_forever()
# a plain kill (or the end of a background task) must take the Hub, its `tail` and its `dns-sd` with it: the Hub is in a session of its own
signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
signal.signal(signal.SIGINT, lambda *_: sys.exit(0))
try: asyncio.run(main())
finally: stop_hub()
