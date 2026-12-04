#include "net.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>
#include <sys/time.h>

#include "config.h"
#include "niramaya_core.h"

namespace {

const bool kHttps = String(API_BASE_URL).startsWith("https://");

bool clockOk() { return time(nullptr) > 1700000000; }

void setClock(time_t t) { timeval tv = {t, 0}; settimeofday(&tv, nullptr); }

String nonce() {
  uint8_t b[16];
  esp_fill_random(b, sizeof(b));
  return String(niramaya::toHex(b, sizeof(b)).c_str());
}

// One signed request. The signature covers the method, the path with its query, the time, a one use nonce and the body.
Resp send(const char* method, const String& pathWithQuery, const char* contentType, const uint8_t* body, size_t len, bool retried = false, bool keepAlive = false) {
  Resp r;
  if (!netUp()) return r;
  String ts = String((unsigned long)time(nullptr));
  String n = nonce();
  String sig = niramaya::sign(DEVICE_SECRET, method, pathWithQuery.c_str(), ts.c_str(), n.c_str(), body, len).c_str();

  // keepAlive: one connection reused across requests (polling every 1.5 s, a new TLS handshake each time is the slow part)
  static HTTPClient keptHttp;
  static WiFiClient keptPlain;
  static WiFiClientSecure keptSecure;
  HTTPClient localHttp;
  WiFiClient localPlain;
  WiFiClientSecure localSecure;
  HTTPClient& http = keepAlive ? keptHttp : localHttp;
  WiFiClient& plain = keepAlive ? keptPlain : localPlain;
  WiFiClientSecure& secure = keepAlive ? keptSecure : localSecure;
  if (keepAlive) http.setReuse(true);
  bool ok;
  if (kHttps) {
#ifdef API_CA_CERT
    if (!keepAlive || !secure.connected()) secure.setCACert(API_CA_CERT);
    ok = http.begin(secure, String(API_BASE_URL) + pathWithQuery);
#else
    Serial.println("https needs API_CA_CERT in secrets.h, refusing to talk without verifying the server");
    return r;
#endif
  } else {
    ok = http.begin(plain, String(API_BASE_URL) + pathWithQuery);
  }
  if (!ok) return r;
  http.setTimeout(15000);
  http.addHeader("Content-Type", contentType);
  http.addHeader("X-Device-Id", DEVICE_ID);
  http.addHeader("X-Device-Timestamp", ts);
  http.addHeader("X-Device-Nonce", n);
  http.addHeader("X-Device-Signature", sig);
  r.status = http.sendRequest(method, const_cast<uint8_t*>(body), len);
  if (r.status > 0) r.body = http.getString();
  http.end();

  JsonDocument doc;
  if (r.status > 0 && !deserializeJson(doc, r.body)) {
    if (r.status >= 300) r.code = doc["error"]["code"] | "UNKNOWN";
    // The clock drifted: take the server's time once and try again with a fresh nonce.
    if (r.code == "DEVICE_CLOCK_SKEW" && !retried && doc["error"]["details"]["server_time"].is<long>()) {
      setClock((time_t)doc["error"]["details"]["server_time"].as<long>());
      return send(method, pathWithQuery, contentType, body, len, true, keepAlive);
    }
  } else if (r.status >= 300) {
    r.code = "UNKNOWN";
  }
  return r;
}

}  // namespace

bool netUp() {
  if (WiFi.status() == WL_CONNECTED) return true;
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) delay(250);
  return WiFi.status() == WL_CONNECTED;
}

bool netBegin() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  if (!netUp()) return false;
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  for (int i = 0; i < 60 && !clockOk(); i++) delay(250);
  Serial.printf("wifi %s, clock %s\n", WiFi.localIP().toString().c_str(), clockOk() ? "ok" : "NOT SET");
  return clockOk();
}

Resp apiPostJson(const String& path, const String& json) {
  return send("POST", path, "application/json", reinterpret_cast<const uint8_t*>(json.c_str()), json.length());
}

Resp apiGet(const String& pathWithQuery) {
  return send("GET", pathWithQuery, "application/json", nullptr, 0, false, true);   // polling: one connection reused
}

Resp apiPostMultipart(const String& path, const String& qr, const String& commandId, const uint8_t* jpeg, size_t len, const char* filename) {
  String boundary = "----niramaya" + nonce();
  String head = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"qr_string\"\r\n\r\n" + qr + "\r\n--" + boundary +
                "\r\nContent-Disposition: form-data; name=\"command_id\"\r\n\r\n" + commandId + "\r\n--" + boundary +
                "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"" + filename +
                "\"\r\nContent-Type: application/octet-stream\r\n\r\n";
  String tail = "\r\n--" + boundary + "--\r\n";
  size_t total = head.length() + len + tail.length();
  uint8_t* buf = static_cast<uint8_t*>(ps_malloc(total));   // the image is too big for normal RAM
  if (!buf) return Resp();
  memcpy(buf, head.c_str(), head.length());
  memcpy(buf + head.length(), jpeg, len);
  memcpy(buf + head.length() + len, tail.c_str(), tail.length());
  Resp r = send("POST", path, ("multipart/form-data; boundary=" + boundary).c_str(), buf, total);
  free(buf);
  return r;
}
