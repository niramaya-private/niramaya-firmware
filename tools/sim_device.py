#!/usr/bin/env python3
"""Desk device simulator. Signs requests exactly like the ESP32 firmware (spec: niramaya-docs, skill device-protocol).
Standard library only, so it runs anywhere with Python 3.8+. The real device is only a camera: it scans the patient's QR and
photographs a document when the doctor asks from the web app.

  export API_BASE=http://localhost:8000 DEVICE_ID=<uuid> DEVICE_SECRET=<hex>
  sim_device.py scan    "NP1:<10 characters>"            tell the server a QR was read (checks the patient in, grants access)
  sim_device.py poll                                     ask once what to do: {command: null | "capture_document", id}
  sim_device.py watch   "NP1:..." photo.jpg [seconds]    poll every 1.5 s like the board, and when the doctor asks for a document
                                                         upload photo.jpg as the answer (default wait 90 s)
  sim_device.py capture "NP1:..." photo.jpg <command_id> answer a command by hand
  sim_device.py fail    <command_id> [CODE]              tell the server the camera failed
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


def show(status, out):
    print(status, json.dumps(out))
    return 0 if status < 300 else 1


def answer(qr, path, command_id):
    with open(path, "rb") as f:
        body, ctype = multipart({"qr_string": qr, "command_id": command_id}, os.path.basename(path), f.read())
    return show(*call("POST", "/api/hardware/document-capture", body, ctype))


def watch(qr, path, seconds):
    handled, end = None, time.time() + seconds
    while time.time() < end:
        status, out = call("GET", "/api/hardware/commands")
        if status >= 300:
            return show(status, out)
        d = out["data"]
        if d["command"] == "capture_document" and d["id"] != handled:
            handled = d["id"]
            print("command", d["id"], "expires", d["expires_at"], "taking the photo")
            return answer(qr, path, d["id"])
        time.sleep(1.5)
    print("no command arrived")
    return 1


def main(argv):
    cmds = {"scan": 3, "poll": 2, "watch": 4, "capture": 5, "fail": 3}
    if len(argv) < 2 or argv[1] not in cmds or len(argv) < cmds[argv[1]]:
        print(__doc__)
        return 2
    cmd = argv[1]
    if cmd == "scan":
        return show(*call("POST", "/api/hardware/qr-scan", json.dumps({"qr_string": argv[2]}).encode()))
    if cmd == "poll":
        return show(*call("GET", "/api/hardware/commands"))
    if cmd == "watch":
        return watch(argv[2], argv[3], int(argv[4]) if len(argv) > 4 else 90)
    if cmd == "capture":
        return answer(argv[2], argv[3], argv[4])
    return show(*call("POST", "/api/hardware/commands/%s/fail" % argv[2], json.dumps({"code": argv[3] if len(argv) > 3 else "CAMERA"}).encode()))


if __name__ == "__main__":
    sys.exit(main(sys.argv))
