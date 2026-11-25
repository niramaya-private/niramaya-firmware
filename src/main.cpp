// Niramaya desk device. See niramaya-docs skill device-protocol for the contract this follows.
//   blue slow blink  looking for a patient's QR code
//   green            patient ready. one tap = "ready to be seen", hold = photograph a document, double tap = start or stop recording
//   red blink        recording the visit. The server checks consent on every chunk and any refusal stops it here at once
//   orange fast      the server said no, or the network failed
#include <Arduino.h>
#include <ArduinoJson.h>

#include "audio.h"
#include "camera.h"
#include "config.h"
#include "led.h"
#include "net.h"
#include "niramaya_core.h"
#include "pins.h"

enum class State { Looking, Ready, Recording };

static State state = State::Looking;
static String qr, consultId, lastQr;
static unsigned long readyAt = 0, lastScanAt = 0, errorUntil = 0;
static uint32_t seq = 0;
static int failures = 0;

// ---- feedback ----
static void fail(const String& code) {
  Serial.printf("refused or failed: %s\n", code.c_str());
  errorUntil = millis() + 2500;
}

static void backToLooking(const char* why) {
  Serial.printf("back to looking: %s\n", why);
  if (state == State::Recording) audioStop();
  state = State::Looking;
  qr = ""; consultId = "";
}

// These answers mean the QR or the consent is no longer valid, so the device forgets the patient.
static bool endsSession(const String& code) {
  return code == "QR_INVALID" || code == "QR_EXPIRED" || code == "QR_REVOKED" || code == "NOT_SCANNED" || code == "CONSENT_REQUIRED";
}

// ---- the button: tap, double tap, hold ----
enum class Press { None, Single, Double, Long };

static Press readButton() {
  static bool down = false;
  static unsigned long pressedAt = 0, lastTapAt = 0, lastEdge = 0;
  static int taps = 0;
  bool now = digitalRead(BUTTON_PIN) == LOW;
  unsigned long t = millis();
  if (now != down && t - lastEdge > 30) {                     // debounce
    lastEdge = t;
    down = now;
    if (down) pressedAt = t;
    else if (t - pressedAt >= LONG_PRESS_MS) { taps = 0; return Press::Long; }
    else { taps++; lastTapAt = t; }
  }
  if (taps > 0 && !down && t - lastTapAt > DOUBLE_TAP_MS) {
    Press p = taps >= 2 ? Press::Double : Press::Single;
    taps = 0;
    return p;
  }
  return Press::None;
}

// ---- actions ----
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
    qr = c; readyAt = millis(); state = State::Ready;
  } else fail(r.code.length() ? r.code : String("NETWORK"));
}

static void trigger() {
  JsonDocument d; d["qr_string"] = qr;
  String body; serializeJson(d, body);
  Resp r = apiPostJson("/api/hardware/consult-trigger", body);
  if (r.status == 200) Serial.println("doctor told: patient is ready");
  else { fail(r.code.length() ? r.code : String("NETWORK")); if (endsSession(r.code)) backToLooking(r.code.c_str()); }
}

static void photograph() {
  ledShow(Led::Busy);
  uint8_t* jpeg = nullptr; size_t len = 0;
  if (!cameraPhoto(&jpeg, &len)) { fail("CAMERA"); return; }
  Resp r = apiPostMultipart("/api/hardware/document-capture", qr, jpeg, len, "capture.jpg");
  free(jpeg);
  if (r.status == 201) Serial.printf("document sent, %u bytes\n", (unsigned)len);
  else { fail(r.code.length() ? r.code : String("NETWORK")); if (endsSession(r.code)) backToLooking(r.code.c_str()); }
  cameraBegin(CamMode::Scan);
}

static void startRecording() {
  JsonDocument d; d["qr_string"] = qr;
  String body; serializeJson(d, body);
  Resp r = apiPostJson("/api/hardware/consult-start", body);     // the server refuses unless the patient allowed recording
  if (r.status != 200) { fail(r.code.length() ? r.code : String("NETWORK")); if (endsSession(r.code) && r.code != "CONSENT_REQUIRED") backToLooking(r.code.c_str()); return; }
  JsonDocument j; deserializeJson(j, r.body);
  consultId = j["data"]["consult_id"].as<String>();
  seq = 0; failures = 0;
  audioStart();
  state = State::Recording;
  Serial.printf("recording consult %s\n", consultId.c_str());
}

static void stopRecording(const char* why) {
  audioStop();
  state = State::Ready;
  Serial.printf("recording stopped: %s (%u chunks dropped)\n", why, (unsigned)audioDropped());
}

// One finished chunk goes up. Any 4xx means "stop": the patient withdrew consent, the consult ended, or the device was revoked.
static void upload(int16_t* chunk) {
  Resp r = apiPostRaw(String(niramaya::audioChunkPath(consultId.c_str(), seq).c_str()), reinterpret_cast<uint8_t*>(chunk), niramaya::kChunkBytes);
  audioRelease(chunk);
  seq++;
  if (r.status == 202) { failures = 0; return; }
  if (r.status >= 400 && r.status < 500) {
    fail(r.code);
    stopRecording(r.code.c_str());
    if (endsSession(r.code)) backToLooking(r.code.c_str());
    return;
  }
  if (++failures >= MAX_UPLOAD_FAILURES) { fail("NETWORK"); stopRecording("network kept failing"); }
}

void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  ledShow(Led::Busy);
  Serial.println("niramaya desk device");
  while (!netBegin()) { Serial.println("no wifi or no clock, retrying"); ledShow(Led::Error); delay(3000); }
  if (!cameraBegin(CamMode::Scan)) Serial.println("camera not available");
  if (!audioBegin()) Serial.println("microphone not available");
}

void loop() {
  unsigned long now = millis();
  Press p = readButton();

  switch (state) {
    case State::Looking: {
      std::string code;
      if (cameraReadQr(code) && niramaya::validQr(code)) scanned(code);
      break;
    }
    case State::Ready:
      if (now - readyAt > READY_MS) { backToLooking("the scan window ended"); break; }
      if (p == Press::Single) trigger();
      else if (p == Press::Long) photograph();
      else if (p == Press::Double) startRecording();
      break;
    case State::Recording:
      if (p == Press::Double || p == Press::Single || p == Press::Long) { stopRecording("button"); break; }
      if (int16_t* c = audioTake()) upload(c);
      break;
  }

  if (now < errorUntil) ledShow(Led::Error);
  else ledShow(state == State::Looking ? Led::Looking : state == State::Ready ? Led::Ready : Led::Recording);
  delay(state == State::Looking ? 60 : 10);
}
