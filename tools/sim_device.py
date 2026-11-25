#!/usr/bin/env python3
"""Desk device simulator. Signs requests exactly like the ESP32 firmware will (spec: niramaya-docs, skill
device-protocol). Standard library only, so it runs anywhere with Python 3.8+.

  export API_BASE=http://localhost:8000 DEVICE_ID=<uuid> DEVICE_SECRET=<hex>
  sim_device.py scan    "niramaya:patient:<token>"
  sim_device.py trigger "niramaya:patient:<token>"
  sim_device.py capture "niramaya:patient:<token>" report.txt
  sim_device.py consult "niramaya:patient:<token>" "Start Augmentin 625 mg twice daily for 5 days." "Review after a week."

`consult` starts a recording session and streams 16 kHz PCM16 chunks like the board's microphone would. Without a real
microphone each sentence is carried as fake speech (the marker NIRAMAYA-SPEECH:), which the API's offline speech
provider understands. The patient must have allowed recording in the QR.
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


def fake_speech(text, seconds=1.5):
    return (b"NIRAMAYA-SPEECH:" + text.encode() + b"\x00").ljust(int(16000 * 2 * seconds), b"\x00")


def consult(qr, sentences):
    status, out = call("POST", "/api/hardware/consult-start", json.dumps({"qr_string": qr}).encode())
    print(status, json.dumps(out))
    if status >= 300:
        return 1
    cid, seq = out["data"]["consult_id"], 0
    for text in sentences:
        # one chunk with the speech plus four of silence completes a 5 chunk window on the server
        for chunk in [fake_speech(text)] + [b"\x00" * 48000] * 4:
            path = "/api/hardware/audio-chunk?consult_id=%s&seq=%d&rate=16000&fmt=pcm_s16le" % (cid, seq)
            status, out = call("POST", path, chunk, "application/octet-stream")
            if status >= 300:
                print(status, json.dumps(out), "(stop recording)")
                return 1
            seq += 1
        print("sent", seq, "chunks:", text[:60])
    return 0


def main(argv):
    if len(argv) < 3 or argv[1] not in ("scan", "trigger", "capture", "consult"):
        print(__doc__)
        return 2
    cmd, qr = argv[1], argv[2]
    if cmd == "consult":
        return consult(qr, argv[3:] or ["Start Dolo 650 mg thrice daily after food for 3 days."])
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
