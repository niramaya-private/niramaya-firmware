# niramaya-firmware

Firmware and simulator for the Niramaya desk device, an ESP32-S3 with a camera and nothing else. It reads the patient's QR code from their phone and, when the doctor asks from the web app, photographs a document and uploads it. It holds no clinical logic: the server decides everything, and any refusal ends the session on the device. Consult recording is done by the doctor's web app, not by this device.

Part of the Niramaya capstone, TIET Patiala, CPG 2026-28.

## Hardware
- Freenove ESP32-S3-WROOM CAM: ESP32-S3 N16R8 (16 MB flash, 8 MB octal PSRAM) with an OV2640 camera.
- No button, no microphone, no other wiring. The status light is the board's own RGB LED (GPIO 48).
- Pins are in `include/pins.h`. Check them against your board.

| Part | Pins |
|---|---|
| Camera | XCLK 15, SDA 4, SCL 5, D0 to D7 on 11 9 8 10 12 18 17 16, VSYNC 6, HREF 7, PCLK 13 |
| LED | GPIO 48 (RGB, on the board) |

## How it fits
The device is one client of the Niramaya system. All repos live under [github.com/niramaya-private](https://github.com/niramaya-private).

| Repo | Role |
|---|---|
| niramaya-api | Backend and system of record. Serves the `/api/hardware` endpoints this device calls |
| niramaya-web | Doctor dashboard. The doctor presses Capture document here |
| niramaya-admin | Admin console. Registers devices (id and secret) and shows the debug camera view |
| niramaya-ios | Patient app. Draws the QR code |
| niramaya-bot | Telegram patient bot |
| niramaya-infra | AWS Terraform |
| niramaya-docs | Spec and the device protocol |

Flow: the patient's app shows a QR, the device scans it and posts it to the API, the API grants the assigned doctor access and notifies the web app. The doctor can then request a document photo. The device polls for that request, shoots, and uploads the image with the command id.

## Signed request protocol
Every request carries `X-Device-Id`, `X-Device-Timestamp` (unix seconds, server accepts plus or minus 300 s), `X-Device-Nonce` (random hex, single use) and `X-Device-Signature`: hex HMAC-SHA256, keyed with the device secret, over

```
METHOD\nPATH_WITH_QUERY\nTIMESTAMP\nNONCE\nhex(sha256(raw body))
```

The path is exactly what is sent, including the `/api` prefix. Endpoints used, all under `/api/hardware`:

- `POST /qr-scan`: report a scanned code.
- `GET /commands`: poll for work, every 1.5 s while a patient is ready. Also sent as an idle heartbeat every 45 s so the desk shows the board as connected.
- `POST /document-capture`: multipart upload that answers a command. Without a command id the server refuses it.
- `POST /commands/{id}/fail`: tell the server the camera failed.

Refusals such as `QR_INVALID`, `QR_EXPIRED`, `QR_REVOKED` and `CONSENT_REQUIRED` make the device forget the patient. `lib/niramaya_core` holds the signing and QR rules as plain C++ so they also build on a Mac. The full contract is the `device-protocol` skill in niramaya-docs.

## Build and flash
Requires PlatformIO.

```
cp include/secrets.h.example include/secrets.h     # then edit it
pio run                                            # compile
pio run -t upload && pio device monitor            # flash and watch the serial log
```

`include/secrets.h` is gitignored. Fill in:
- `WIFI_SSID`, `WIFI_PASSWORD`: the ESP32-S3 supports 2.4 GHz WiFi only. A 5 GHz only network will not connect.
- `API_BASE_URL`: the API address.
- `DEVICE_ID`, `DEVICE_SECRET`: register the device in the admin console first. The secret is shown once.
- `API_CA_CERT`: required for https (the PEM of the root that signed the server certificate, for example Let's Encrypt ISRG Root X1). Without it the device refuses https rather than trusting anyone.

Never commit `secrets.h`.

Build environments: `esp32s3` (normal), `esp32s3-debug` (verbose serial log), `esp32s3-view` (debug build that streams camera frames to the admin console to aim and focus the camera; never deploy it).

## Status LED
| Light | Meaning |
|---|---|
| Blue, slow blink | Looking for a QR code |
| Green | Patient scanned and ready for 9 minutes. The device polls for a document request |
| White | Working: sending a scan, taking or uploading a photo |
| Orange, fast blink | The server refused or the network failed |

## Reading a QR reliably
The OV2640 lens is fixed focus for far distances. Peel the protective film off the lens, turn the lens barrel until a QR held 15 to 20 cm away is sharp, and use the `esp32s3-view` build to check. The patient should hold the phone flat, square to the lens, at full brightness, with no glare and no window or lamp behind it. Serial prints scan statistics every 5 seconds.

## Device simulator
`tools/sim_device.py` signs requests exactly like the firmware, using only the Python standard library (3.8+). Use it to exercise the API with no board.

```
export API_BASE=http://localhost:8000 DEVICE_ID=<uuid> DEVICE_SECRET=<secret>
python3 tools/sim_device.py scan    "NP1:<10 characters>"
python3 tools/sim_device.py poll
python3 tools/sim_device.py watch   "NP1:..." photo.jpg [seconds]
python3 tools/sim_device.py capture "NP1:..." photo.jpg <command_id>
python3 tools/sim_device.py fail    <command_id> [CODE]
```

`watch` polls every 1.5 s like the board and uploads `photo.jpg` when the doctor requests a document.

## Status
Verified:
- The firmware compiles and links for the ESP32-S3.
- The signing core, built on a Mac, matched Python's SHA-256 and HMAC on 153 random inputs. A request it signed was accepted by the live API and a tampered one was refused.
- The simulator exercises the same protocol against the API.

Not verified on real hardware: camera pin map, QR decode speed and reliability, WiFi reconnects, TLS against a real certificate, the camera mode switch for document photos, and the sensor settings. Treat these as untested until a board is flashed and run.

## Team
Om Rajpal, Jasvin Taneja, Dhruv Gupta, Mudrika Kumawat, Jasleen Kaur. Mentor: Dr. Payal Mittal. Thapar Institute of Engineering and Technology, Patiala, CPG 2026-28.

---
Decision support only. All data is synthetic.
