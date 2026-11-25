#!/usr/bin/env python3
"""Desk device simulator. Signs requests exactly like the ESP32 firmware will (spec: niramaya-docs, skill
device-protocol). Standard library only, so it runs anywhere with Python 3.8+.

  export API_BASE=http://localhost:8000 DEVICE_ID=<uuid> DEVICE_SECRET=<hex>
  sim_device.py scan    "niramaya:patient:<token>"
  sim_device.py trigger "niramaya:patient:<token>"
  sim_device.py capture "niramaya:patient:<token>" report.txt
"""
import hashlib
import hmac
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid


def sign(secret, method, path_with_query, ts, nonce, body):
    msg = "\n".join([method, path_with_query, ts, nonce, hashlib.sha256(body).hexdigest()])
    return hmac.new(secret.encode(), msg.encode(), hashlib.sha256).hexdigest()


def call(method, path, body=b"", content_type="application/json"):
    base = os.environ.get("API_BASE", "http://localhost:8000").rstrip("/")
    did, secret = os.environ["DEVICE_ID"], os.environ["DEVICE_SECRET"]
    ts, nonce = str(int(time.time())), uuid.uuid4().hex
    headers = {"X-Device-Id": did, "X-Device-Timestamp": ts, "X-Device-Nonce": nonce,
               "X-Device-Signature": sign(secret, method, path, ts, nonce, body), "Content-Type": content_type}
    req = urllib.request.Request(base + path, data=body if method != "GET" else None, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=15) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        try:
            return e.code, json.loads(e.read())
        except Exception:
            return e.code, {"error": {"code": "NOT_JSON"}}


def multipart(fields, filename, data):
    b = "----niramaya" + uuid.uuid4().hex
    parts = b"".join(f'--{b}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode() for k, v in fields.items())
    parts += (f'--{b}\r\nContent-Disposition: form-data; name="file"; filename="{filename}"\r\n'
              f"Content-Type: application/octet-stream\r\n\r\n").encode() + data + f"\r\n--{b}--\r\n".encode()
    return parts, f"multipart/form-data; boundary={b}"


def main(argv):
    if len(argv) < 3 or argv[1] not in ("scan", "trigger", "capture"):
        print(__doc__)
        return 2
    cmd, qr = argv[1], argv[2]
    if cmd == "scan":
        status, out = call("POST", "/api/hardware/qr-scan", json.dumps({"qr_string": qr}).encode())
    elif cmd == "trigger":
        status, out = call("POST", "/api/hardware/consult-trigger", json.dumps({"qr_string": qr}).encode())
    else:
        if len(argv) < 4:
            print("capture needs a file")
            return 2
        with open(argv[3], "rb") as f:
            body, ctype = multipart({"qr_string": qr}, os.path.basename(argv[3]), f.read())
        status, out = call("POST", "/api/hardware/document-capture", body, ctype)
    print(status, json.dumps(out))
    return 0 if status < 300 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
