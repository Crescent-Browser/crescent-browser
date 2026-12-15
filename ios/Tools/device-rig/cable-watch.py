#!/usr/bin/env python3
# A tiny page for the device tests: is the iPhone's USB cable (a network link to this Mac) plugged in right now?
import http.server, os, subprocess

# the interface the phone's cable creates on this computer (en12 on the one this was written on: `ifconfig` shows a new link-local 169.254.x.x one when it is plugged in)
IFACE = os.environ.get("CRESCENT_CABLE_IF", "en12")

def plugged():
    r = subprocess.run(["/sbin/ifconfig", IFACE], capture_output=True, text=True)
    return r.returncode == 0 and "status: active" in r.stdout and "inet 169.254" in r.stdout

class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        on = plugged()
        colour, word = ("#c62828", "CABLE PLUGGED IN: unplug it before the test") if on else ("#2e7d32", "CABLE UNPLUGGED: go ahead")
        body = (f"<!doctype html><meta http-equiv=refresh content=2><meta name=viewport content='width=device-width'>"
                f"<body style='margin:0;background:{colour};color:white;font:700 34px -apple-system;display:flex;align-items:center;justify-content:center;height:100vh;text-align:center'>"
                f"{word}</body>").encode()
        self.send_response(200); self.send_header("Content-Type", "text/html"); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def log_message(self, *a): pass

http.server.ThreadingHTTPServer(("127.0.0.1", 8798), H).serve_forever()
