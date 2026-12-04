#include "view.h"

#include <Arduino.h>
#include <WebServer.h>
#include <WiFi.h>

#include "camera.h"
#ifdef NIRAMAYA_VIEW
#include <WebSocketsClient.h>
#endif
#include <esp_random.h>
#include <time.h>

#include "config.h"
#include "net.h"
#include "niramaya_core.h"

#ifdef NIRAMAYA_VIEW
static WebServer server(80);

static const char PAGE[] PROGMEM = R"HTML(<!doctype html><meta name=viewport content="width=device-width,initial-scale=1"><title>Niramaya desk camera</title>
<style>body{font-family:system-ui;margin:0;background:#12261b;color:#fff;text-align:center}img{width:min(96vw,640px);border:3px solid #444;border-radius:8px;margin-top:12px;image-rendering:auto}
#s{margin:10px auto;max-width:640px;font-size:15px;line-height:1.5}b{color:#8fe3ae}.bad{color:#ffb4b4}small{opacity:.7}</style>
<h2>Desk camera (debug view)</h2><img id=i alt="camera frame"><div id=s>starting</div>
<small>This is what the QR scanner sees. Hold a QR code about 15 to 25 cm away, flat and well lit.</small>
<script>
async function tick(){try{const r=await fetch('/status.json',{cache:'no-store'});const s=await r.json();
const age=s.frame_age_ms;const ok=age<2000;
document.getElementById('s').innerHTML=(ok?'<b>Camera running</b>':'<span class=bad>No new frames for '+Math.round(age/1000)+' s</span>')+
' &middot; '+s.width+'x'+s.height+' &middot; '+s.frames+' frames<br>QR-like patterns in view: <b>'+s.candidates+'</b> &middot; decoded so far: <b>'+s.decoded+'</b>'+
'<br>'+s.fps.toFixed(1)+' frames/s &middot; decode mean <b>'+s.decode_mean_ms.toFixed(0)+' ms</b>, max '+s.decode_max_ms.toFixed(0)+' ms &middot; '+s.attempts+' tries, '+s.decoded_full+' needed the full frame<br>brightness '+s.brightness+' of 255 &middot; last error: <b>'+s.last_error+'</b>'+
(s.last_text?'<br>last decoded: <b>'+s.last_text+'&hellip;</b> ('+Math.round(s.last_decode_age_ms/1000)+' s ago)':'')+'<br>state: <b>'+s.state+'</b>';
document.getElementById('i').src='/frame.jpg?'+Date.now();}catch(e){document.getElementById('s').innerHTML='<span class=bad>lost connection to the device</span>'}
setTimeout(tick,500)}tick()
</script>)HTML";

extern const char* deviceStateName();

void viewBegin() {
  server.on("/", []() { server.send_P(200, "text/html", PAGE); });
  server.on("/frame.jpg", []() {
    uint8_t* jpg = nullptr; size_t len = 0;
    if (!cameraSnapshotJpeg(&jpg, &len)) { server.send(503, "text/plain", "no frame yet"); return; }
    server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "image/jpeg", reinterpret_cast<const char*>(jpg), len);
    free(jpg);
  });
  server.on("/status.json", []() {
    const CamStats& s = cameraStats();
    cameraViewTouch();
    char b[560];
    snprintf(b, sizeof(b), "{\"frames\":%lu,\"frame_age_ms\":%lu,\"width\":%d,\"height\":%d,\"candidates\":%d,\"decoded\":%lu,\"decoded_full\":%lu,\"attempts\":%lu,\"fps\":%.1f,\"decode_mean_ms\":%.1f,\"decode_max_ms\":%.1f,\"brightness\":%d,\"last_error\":\"%s\",\"last_decode_age_ms\":%lu,\"last_text\":\"%s\",\"state\":\"%s\"}",
             (unsigned long)s.frames, (unsigned long)(millis() - s.lastFrameMs), s.width, s.height, s.lastCandidates, (unsigned long)s.decoded,
             (unsigned long)s.decodedFull, (unsigned long)s.attempts, s.fps, s.decodeMeanMs, s.decodeMaxMs, s.mean, s.lastError,
             (unsigned long)(millis() - s.lastDecodeMs), s.lastText, deviceStateName());
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", b);
  });
  server.begin();
  Serial.printf("debug view: http://%s/\n", WiFi.localIP().toString().c_str());
}

void viewHandle() { server.handleClient(); }

static WebSocketsClient wsc;
static volatile bool wsUp = false;

static String randomNonce() {
  uint8_t b[16];
  esp_fill_random(b, sizeof(b));
  return String(niramaya::toHex(b, sizeof(b)).c_str());
}

// Open the websocket with the same signed headers every device request carries. A new nonce each time, so a reconnect is not a replay.
static void openSocket() {
  String base = API_BASE_URL;
  bool tls = base.startsWith("https://");
  String host = base.substring(tls ? 8 : 7);
  int slash = host.indexOf('/'); if (slash > 0) host = host.substring(0, slash);
  uint16_t port = tls ? 443 : 80;
  int colon = host.indexOf(':'); if (colon > 0) { port = host.substring(colon + 1).toInt(); host = host.substring(0, colon); }
  String ts = String((unsigned long)time(nullptr)), n = randomNonce();
  String sig = niramaya::sign(DEVICE_SECRET, "GET", "/api/hardware/camera-stream", ts.c_str(), n.c_str(), nullptr, 0).c_str();
  static String headers;   // the library keeps the pointer
  headers = "X-Device-Id: " DEVICE_ID "\r\nX-Device-Timestamp: " + ts + "\r\nX-Device-Nonce: " + n + "\r\nX-Device-Signature: " + sig;
  wsc.setExtraHeaders(headers.c_str());
#ifdef API_CA_CERT
  if (tls) wsc.beginSslWithCA(host.c_str(), port, "/api/hardware/camera-stream", API_CA_CERT);
  else wsc.begin(host.c_str(), port, "/api/hardware/camera-stream");
#else
  if (tls) { Serial.println("view: https needs API_CA_CERT"); return; }
  wsc.begin(host.c_str(), port, "/api/hardware/camera-stream");
#endif
}

static void onEvent(WStype_t type, uint8_t*, size_t len) {
  if (type == WStype_CONNECTED) { wsUp = true; Serial.println("view: camera stream connected"); }
  else if (type == WStype_DISCONNECTED) { if (wsUp) Serial.println("view: camera stream closed"); wsUp = false; }
  else if (type == WStype_ERROR) Serial.println("view: camera stream error");
  (void)len;
}

static void pushTask(void*) {
  uint32_t lastSent = 0; unsigned long lastTry = 0, lastStats = 0, lastLog = 0; int sent = 0;
  wsc.onEvent(onEvent);
  wsc.disableHeartbeat();
  for (;;) {
    if (!wsUp && millis() - lastTry > 4000) {   // (re)connect with fresh headers
      lastTry = millis();
      wsc.disconnect();
      openSocket();
    }
    wsc.loop();
    const CamStats& s = cameraStats();
    if (wsUp && s.frames != lastSent) {
      uint8_t* jpg = nullptr; size_t len = 0;
      if (cameraSnapshotJpeg(&jpg, &len)) {
        lastSent = s.frames;
        wsc.sendBIN(jpg, len);
        free(jpg);
        sent++;
      }
    }
    if (wsUp && millis() - lastStats > 1000) {
      lastStats = millis();
      char b[320];
      snprintf(b, sizeof(b), "{\"frames\":%lu,\"candidates\":%d,\"decoded\":%lu,\"state\":\"%s\",\"w\":%d,\"h\":%d,\"mean\":%d,\"fps\":%.1f,\"decode_mean_ms\":%.1f,\"decode_max_ms\":%.1f,\"last_error\":\"%s\"}", (unsigned long)s.frames, s.lastCandidates, (unsigned long)s.decoded, deviceStateName(), s.width, s.height, s.mean, s.fps, s.decodeMeanMs, s.decodeMaxMs, s.lastError);
      wsc.sendTXT(b);
    }
    if (millis() - lastLog > 10000) { lastLog = millis(); Serial.printf("view: %d frames sent in 10 s, up=%d, heap %u\n", sent, (int)wsUp, (unsigned)ESP.getFreeHeap()); sent = 0; }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

// Frames go out from their own task on the other core over one websocket, so scanning never waits for the network.
void viewPush() {
  static bool started = false;
  if (started) return;
  started = true;
  xTaskCreatePinnedToCore(pushTask, "viewpush", 16384, nullptr, 1, nullptr, 0);
}
#else
void viewBegin() {}
void viewHandle() {}
void viewPush() {}
#endif
