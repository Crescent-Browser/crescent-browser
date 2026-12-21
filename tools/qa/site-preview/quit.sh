#!/bin/zsh
# quit.sh <port> <pid>: Browser.close over CDP, wait for exit
port=$1; pid=$2
python3 - "$port" <<'PY'
import sys, json, urllib.request, socket, base64, os
port=sys.argv[1]
v=json.load(urllib.request.urlopen(f'http://127.0.0.1:{port}/json/version', timeout=3))
url=v['webSocketDebuggerUrl']; path=url.split(str(port),1)[1]
s=socket.create_connection(('127.0.0.1',int(port)),timeout=3)
key=base64.b64encode(os.urandom(16)).decode()
s.send((f'GET {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode())
s.recv(4096)
payload=json.dumps({'id':1,'method':'Browser.close'}).encode()
mask=os.urandom(4)
frame=bytes([0x81,0x80|len(payload)])+mask+bytes(b^mask[i%4] for i,b in enumerate(payload))
s.send(frame)
try: s.recv(4096)
except Exception: pass
PY
for i in {1..60}; do kill -0 $pid 2>/dev/null || { echo exited; exit 0; }; sleep 1; done; echo STILL-RUNNING
