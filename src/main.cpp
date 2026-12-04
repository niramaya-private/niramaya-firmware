// Niramaya desk device: an ESP32-S3 and a camera, nothing else. See niramaya-docs skill device-protocol for the contract.
//   blue slow blink  looking for a patient's QR code
//   green            patient scanned. The doctor can ask for a document photo from the web app, the device polls for it
//   white            working (sending the scan, taking or uploading a photo)
//   orange fast      the server said no, or the network failed
// Core 1 decodes QR codes (camera.cpp). Everything here runs on core 0 with wifi.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "camera.h"
#include "config.h"
#include "led.h"
#include "net.h"
#include "niramaya_core.h"
#include "pins.h"
#include "view.h"

enum class State { Looking, Ready };

static State state = State::Looking;
const char* deviceStateName() { return state == State::Looking ? "looking for a QR code" : "patient ready"; }
static String qr, lastQr, handledCommand;
static unsigned long readyAt = 0, lastScanAt = 0, errorUntil = 0, lastPollAt = 0, lastBeatAt = 0;
static bool beatedOnce = false;
static const unsigned long BEAT_MS = 45000;   // the doctor app calls a device online if the server heard from it in the last 5 minutes

static void fail(const String& code) {
  Serial.printf("refused or failed: %s\n", code.c_str());
  errorUntil = millis() + 2500;
}

static void backToLooking(const char* why) {
  Serial.printf("back to looking: %s\n", why);
  state = State::Looking;
  qr = "";
}

// These answers mean the QR or the consent is no longer valid, so the device forgets the patient.
static bool endsSession(const String& code) {
  return code == "QR_INVALID" || code == "QR_EXPIRED" || code == "QR_REVOKED" || code == "CONSENT_REQUIRED";
}

static void scanned(const std::string& code) {
  String c = code.c_str();
  if (c == lastQr && millis() - lastScanAt < RESCAN_SAME_QR_MS) return;
  lastQr = c; lastScanAt = millis();
  ledShow(Led::Busy);
  JsonDocument d; d["qr_string"] = c;
  String body; serializeJson(d, body);
  Resp r = apiPostJson("/api/hardware/qr-scan", body);
  if (r.status == 200) {
    JsonDocument j; deserializeJson(j, r.body);
    Serial.printf("scanned %s, %d years\n", j["data"]["patient"]["first_name"].as<const char*>(), j["data"]["patient"]["age"].as<int>());
    qr = c; readyAt = millis(); lastPollAt = 0; state = State::Ready;
  } else fail(r.code.length() ? r.code : String("NETWORK"));
}

// The doctor asked for a document photo. Switch the camera to JPEG, shoot, switch back (all inside cameraPhoto), upload with the command id.
static void photograph(const String& commandId) {
  Serial.printf("document photo requested (%s)\n", commandId.c_str());
  ledShow(Led::Busy);
  uint8_t* jpeg = nullptr; size_t len = 0;
  if (!cameraPhoto(&jpeg, &len)) {
    fail("CAMERA");
    JsonDocument d; d["code"] = "CAMERA";
    String body; serializeJson(d, body);
    apiPostJson("/api/hardware/commands/" + commandId + "/fail", body);   // so the doctor sees it failed instead of waiting
    return;
  }
  Resp r = apiPostMultipart("/api/hardware/document-capture", qr, commandId, jpeg, len, "capture.jpg");
  free(jpeg);
  if (r.status == 201) Serial.printf("document sent, %u bytes\n", (unsigned)len);
  else { fail(r.code.length() ? r.code : String("NETWORK")); if (endsSession(r.code)) backToLooking(r.code.c_str()); }
}

// Ask the server what to do. It answers {command: null} or {command: "capture_document", id}. Delivery repeats until done, so remember the id.
static void pollCommands() {
  Resp r = apiGet("/api/hardware/commands");
  if (r.status != 200) { if (r.status == 0 || r.status >= 500) fail(String("NETWORK")); return; }
  JsonDocument j;
  if (deserializeJson(j, r.body)) return;
  const char* cmd = j["data"]["command"] | "";
  String id = j["data"]["id"] | "";
  if (strcmp(cmd, "capture_document") == 0 && id.length() && id != handledCommand) {
    handledCommand = id;
    photograph(id);
  }
}

// Idle heartbeat: a signed poll tells the server the board is alive, so the desk shows it as connected before any scan.
static void heartbeat() {
  Resp r = apiGet("/api/hardware/commands");
  Serial.printf("heartbeat %d\n", r.status);
}

static void appLoop();

void setup() {
  Serial.begin(115200);
  ledShow(Led::Busy);
  Serial.println("niramaya desk device");
  while (!netBegin()) { Serial.println("no wifi or no clock, retrying"); ledShow(Led::Error); delay(3000); }
  if (!cameraStart()) Serial.println("camera not available");
  viewBegin();
  // The app (network, state) runs on core 0 with wifi; core 1 is left to the QR decoder.
  xTaskCreatePinnedToCore([](void*) { for (;;) appLoop(); }, "app", 24576, nullptr, 1, nullptr, 0);
}

void loop() { vTaskDelete(nullptr); }   // the Arduino loop task lives on core 1, which the decoder owns

static void appLoop() {
  viewHandle();
  viewPush();
  unsigned long now = millis();

  std::string code;
  if (cameraReadQr(code) && niramaya::validQr(code)) scanned(code);   // a new patient can be scanned while another is ready

  if (state == State::Ready) {
    if (now - readyAt > READY_MS) backToLooking("the scan window ended");
    else if (now - lastPollAt >= POLL_MS) { lastPollAt = now; pollCommands(); }
  }

  if (state == State::Looking && (!beatedOnce || now - lastBeatAt >= BEAT_MS)) { beatedOnce = true; lastBeatAt = now; heartbeat(); }

  if (now < errorUntil) ledShow(Led::Error);
  else ledShow(state == State::Looking ? Led::Looking : Led::Ready);
  delay(30);
}
