#!/usr/bin/env python3
"""Packs Tools/test-extension into a signed CRX3 for UI tests.

Usage: python3 -I make-test-crx.py [out.crx]   (default /tmp/crescent-test.crx)
Writes the extension ID to <out>.id. Needs the `openssl` command. Test use only:
the key is generated fresh each run and thrown away.
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import zipfile

here = os.path.dirname(os.path.abspath(__file__))
out = sys.argv[1] if len(sys.argv) > 1 else "/tmp/crescent-test.crx"
source = os.path.join(here, "test-extension")


def varint(n):
    b = bytearray()
    while n >= 0x80:
        b.append((n & 0x7F) | 0x80)
        n >>= 7
    b.append(n)
    return bytes(b)


def field(number, payload):
    return varint(number << 3 | 2) + varint(len(payload)) + payload


with tempfile.TemporaryDirectory() as tmp:
    zip_path = os.path.join(tmp, "ext.zip")
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as z:
        for name in sorted(os.listdir(source)):
            z.write(os.path.join(source, name), name)
    archive = open(zip_path, "rb").read()
    key = os.path.join(tmp, "key.pem")
    subprocess.run(["openssl", "genrsa", "-out", key, "2048"], check=True, capture_output=True)
    spki = subprocess.run(["openssl", "rsa", "-in", key, "-pubout", "-outform", "DER"], check=True, capture_output=True).stdout
    crx_id = hashlib.sha256(spki).digest()[:16]
    signed_header = field(1, crx_id)
    message = b"CRX3 SignedData\x00" + struct.pack("<I", len(signed_header)) + signed_header + archive
    msg_path = os.path.join(tmp, "message.bin")
    open(msg_path, "wb").write(message)
    signature = subprocess.run(["openssl", "dgst", "-sha256", "-sign", key, msg_path], check=True, capture_output=True).stdout
    header = field(2, field(1, spki) + field(2, signature)) + field(10000, signed_header)
    open(out, "wb").write(b"Cr24" + struct.pack("<II", 3, len(header)) + header + archive)
    ext_id = "".join(chr(ord("a") + (b >> 4)) + chr(ord("a") + (b & 15)) for b in crx_id)
    open(out + ".id", "w").write(ext_id)
    print(ext_id)
