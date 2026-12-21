#!/usr/bin/env python3
"""cdp.py <port> <url substring> <js expression> : evaluate JS in the page target whose url contains the substring (stdlib websocket)."""
import sys, json, urllib.request, socket, base64, os, struct
def ws_connect(port, path):
    s = socket.create_connection(('127.0.0.1', int(port)), timeout=5)
    key = base64.b64encode(os.urandom(16)).decode()
    s.send(('GET %s HTTP/1.1\r\nHost: 127.0.0.1:%s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n' % (path, port, key)).encode())
    buf = b''
    while b'\r\n\r\n' not in buf: buf += s.recv(1)
    return s
def ws_send(s, text):
    p = text.encode(); mask = os.urandom(4)
    n = len(p)
    head = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack('>H', n) if n < 65536 else bytes([0x80 | 127]) + struct.pack('>Q', n))
    s.send(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(p)))
def recv_exact(s, n):
    b = b''
    while len(b) < n:
        c = s.recv(n - len(b))
        if not c: raise EOFError
        b += c
    return b
def ws_recv(s):
    h = recv_exact(s, 2); n = h[1] & 0x7f
    if n == 126: n = struct.unpack('>H', recv_exact(s, 2))[0]
    elif n == 127: n = struct.unpack('>Q', recv_exact(s, 8))[0]
    return recv_exact(s, n).decode()
def evaluate(port, needle, expr):
    targets = json.load(urllib.request.urlopen('http://127.0.0.1:%s/json/list' % port, timeout=3))
    t = [t for t in targets if t['type'] == 'page' and needle in t['url']]
    if not t: return {'error': 'no target', 'targets': [x['url'] for x in targets]}
    s = ws_connect(port, t[0]['webSocketDebuggerUrl'].split(str(port), 1)[1])
    ws_send(s, json.dumps({'id': 1, 'method': 'Runtime.evaluate', 'params': {'expression': expr, 'returnByValue': True}}))
    while True:
        m = json.loads(ws_recv(s))
        if m.get('id') == 1: return m.get('result', {}).get('result', {}).get('value', m)
if __name__ == '__main__':
    print(json.dumps(evaluate(sys.argv[1], sys.argv[2], sys.argv[3])))
