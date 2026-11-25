# niramaya-firmware

The Niramaya desk device: an ESP32-S3 that watches for a patient's QR code, lets the doctor press a button to say the patient is ready, photographs a document, and streams the visit's audio only while the server keeps allowing it. Decision support only, synthetic data only. It holds no clinical logic: every decision is the server's, and any refusal stops the device.

## Hardware
ESP32-S3 N16R8 (16 MB flash, 8 MB octal PSRAM), OV2640 camera (Freenove ESP32-S3-WROOM CAM wiring), INMP441 I2S microphone, one button to ground, the board's RGB LED. Pins are in `include/pins.h`. Check them against your board.

| Part | Pins |
|---|---|
| Camera | XCLK 15, SDA 4, SCL 5, D0 to D7 on 11 9 8 10 12 18 17 16, VSYNC 6, HREF 7, PCLK 13 |
| INMP441 | SCK 41, WS 42, SD 2, L/R to ground, VDD 3.3 V |
| Button | GPIO 14 to ground |
| LED | GPIO 48 (RGB) |

## Build and flash
```
cp include/secrets.h.example include/secrets.h     # WiFi, API address, device id and secret
pio run                                            # compile
pio run -t upload && pio device monitor            # flash and watch the serial log
```
Register the device on the web admin page first: it shows the id and the secret once. For https set `API_CA_CERT` (Let's Encrypt root). Without it the device refuses https rather than trusting anyone.

## Using it
| Light | Meaning |
|---|---|
| blue, slow | looking for a QR code, hold the patient's phone in front of the camera |
| green | patient scanned and ready for 9 minutes. Tap: tell the doctor. Hold 1.2 s: photograph a document. Double tap: start or stop recording |
| red, blinking | recording. The server checks consent on every chunk, so if the patient cancels their QR it stops by itself |
| orange | the server refused or the network failed |

## Protocol
Exactly the `device-protocol` skill in niramaya-docs. Requests are signed with HMAC-SHA256 over method, path with query, time, a one time nonce and the body hash. `lib/niramaya_core` holds the signing and QR rules as plain C++ so they also build on a Mac. `tools/sim_device.py` is a stand-in that does the same from a computer when no board is attached.

## What has and has not been run
Run: the firmware compiles and links for the ESP32-S3 with no warnings from this code. The signing core was built on a Mac and gives the same SHA-256 and HMAC as Python on 153 random inputs, and a request signed by it was accepted by the live API while a tampered one was refused.

Not run: any of it on a real board. The camera pin map, QR decoding speed and reliability, microphone gain, WiFi reconnects, TLS against a real certificate and the button timing are all untested until someone flashes it.
