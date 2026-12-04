#include "camera.h"

#include <esp_camera.h>

#include "pins.h"
#include "quirc/quirc.h"

// Pipeline (see niramaya-docs spec 0028):
//   grab task (core 0)   esp_camera_fb_get() in a loop, keeps only the newest frame in one slot, hands the older one back at once
//   decode task (core 1) takes the slot, copies the centre 480x480 (or the whole 640x480 every 4th try) into a preallocated quirc
//                        buffer, gives the camera buffer back, then runs quirc. A slow decode never slows the camera.
// camMx guards the slot and the sensor, so cameraPhoto() can stop both tasks cleanly while it switches to JPEG.
namespace {
// 480x320 (HVGA): the OV2640 delivers grayscale at about 4.6 frames a second at 640x480 and roughly twice that at half the pixels. The short QR (version 2, 25 modules)
// still gets about 6 pixels per module when it fills a third of the width.
constexpr int W = 480, H = 320, CROP = 320, CROP_X = (W - CROP) / 2;
constexpr uint32_t WINDOW_MS = 5000;        // decode timing is averaged over this long
constexpr uint32_t DECODE_STACK = 20480;    // quirc_decode keeps a few KB of locals

CamMode current = CamMode::Scan;
bool up = false;
struct quirc* qCrop = nullptr;
struct quirc* qFull = nullptr;
struct quirc* qHalf = nullptr;              // the centre crop averaged 2x2: blur shrinks with it, and it decodes about four times faster
SemaphoreHandle_t camMx = nullptr;
SemaphoreHandle_t viewMx = nullptr;
camera_fb_t* slotFb = nullptr;              // newest unprocessed frame
uint32_t slotSeq = 0;
TaskHandle_t decodeTaskHandle = nullptr;
volatile bool resReady = false;
char resBuf[160];
volatile size_t resLen = 0;
CamStats stats;
volatile uint32_t viewUntil = 0;            // debug view: copy frames until this millis()
uint8_t* lastGray = nullptr;
size_t lastGrayLen = 0;
int lastW = 0, lastH = 0;

camera_config_t config(CamMode mode) {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = CAM_PIN_D0; c.pin_d1 = CAM_PIN_D1; c.pin_d2 = CAM_PIN_D2; c.pin_d3 = CAM_PIN_D3;
  c.pin_d4 = CAM_PIN_D4; c.pin_d5 = CAM_PIN_D5; c.pin_d6 = CAM_PIN_D6; c.pin_d7 = CAM_PIN_D7;
  c.pin_xclk = CAM_PIN_XCLK; c.pin_pclk = CAM_PIN_PCLK; c.pin_vsync = CAM_PIN_VSYNC; c.pin_href = CAM_PIN_HREF;
  c.pin_sccb_sda = CAM_PIN_SIOD; c.pin_sccb_scl = CAM_PIN_SIOC; c.pin_pwdn = CAM_PIN_PWDN; c.pin_reset = CAM_PIN_RESET;
  c.xclk_freq_hz = 20000000;
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;           // always the newest frame, never a stale queued one
  if (mode == CamMode::Scan) {
    c.pixel_format = PIXFORMAT_GRAYSCALE;     // the decoder only needs luminance, and it saves the JPEG round trip
    c.frame_size = FRAMESIZE_HVGA;            // 480 by 320
    c.fb_count = 2;                           // one is filled while the other is read
  } else {                                    // a document photo: JPEG at 1600 by 1200 stays under the 3 MB upload limit
    c.pixel_format = PIXFORMAT_JPEG;
    c.frame_size = FRAMESIZE_UXGA;
    c.jpeg_quality = 12;
    c.fb_count = 2;
  }
  return c;
}

// A phone screen is a bright light source: the default auto exposure blows the white modules out into the dark ones.
void tuneSensor(CamMode mode) {
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  s->set_exposure_ctrl(s, 1);   // auto exposure
  s->set_aec2(s, 1);            // the better auto exposure algorithm
  s->set_gain_ctrl(s, 1);       // auto gain
  if (mode == CamMode::Scan) {
    s->set_ae_level(s, -1);                  // expose a little darker, white stays white and black stays black
    s->set_gainceiling(s, GAINCEILING_4X);   // a screen is bright, a high gain only adds noise
    s->set_brightness(s, 0);
    s->set_contrast(s, 2);                   // maximum contrast between the dark and light modules
    s->set_sharpness(s, 2);                  // edge enhancement, ignored by sensors that lack it
    s->set_lenc(s, 1);                       // lens shading correction left on, it only touches the corners
  } else {
    s->set_ae_level(s, 0);
    s->set_gainceiling(s, GAINCEILING_8X);
    s->set_brightness(s, 0);
    s->set_contrast(s, 0);
    s->set_sharpness(s, 1);
    s->set_lenc(s, 1);
  }
}

// camMx must be held
bool initLocked(CamMode mode) {
  if (up && current == mode) return true;
  if (slotFb) { esp_camera_fb_return(slotFb); slotFb = nullptr; }
  if (up) { esp_camera_deinit(); up = false; }
  camera_config_t c = config(mode);
  if (esp_camera_init(&c) != ESP_OK) { Serial.println("camera init failed, check the pin map in include/pins.h"); return false; }
  up = true;
  current = mode;
  tuneSensor(mode);
  return true;
}

void noteSharpness(const camera_fb_t* fb) {   // mean absolute horizontal step over a sparse grid in the centre, a cheap focus meter
  uint32_t sum = 0, cnt = 0;
  for (int y = H / 4; y < H * 3 / 4; y += 4) {
    const uint8_t* row = fb->buf + (size_t)y * W;
    for (int x = W / 4; x < W * 3 / 4; x += 2) { int d = (int)row[x + 1] - (int)row[x]; sum += d < 0 ? -d : d; cnt++; }
  }
  stats.sharp = cnt ? (int)(sum * 100 / cnt) : 0;
}

void noteBrightness(const camera_fb_t* fb) {   // every 37th pixel, cheap
  uint32_t sum = 0, cnt = 0;
  for (size_t i = 0; i < fb->len; i += 37) { sum += fb->buf[i]; cnt++; }
  stats.mean = cnt ? (int)(sum / cnt) : 0;
}

void grabTask(void*) {
  uint32_t winStart = millis(), winFrames = 0, lastTry = 0;
  for (;;) {
    xSemaphoreTake(camMx, portMAX_DELAY);
    if (!up && millis() - lastTry > 5000) { lastTry = millis(); initLocked(CamMode::Scan); }
    camera_fb_t* fb = (up && current == CamMode::Scan) ? esp_camera_fb_get() : nullptr;
    if (fb) {
      if (slotFb) esp_camera_fb_return(slotFb);   // the decoder is behind: drop the older frame, never queue
      slotFb = fb;
      slotSeq++;
      stats.frames++; stats.lastFrameMs = millis(); stats.width = fb->width; stats.height = fb->height;
      if (fb->format == PIXFORMAT_GRAYSCALE && (slotSeq % 5) == 0) { noteBrightness(fb); noteSharpness(fb); }
      winFrames++;
    }
    xSemaphoreGive(camMx);
    uint32_t now = millis();
    if (now - winStart >= 1000) { stats.fps = winFrames * 1000.0f / (now - winStart); winStart = now; winFrames = 0; }
    if (fb) xTaskNotifyGive(decodeTaskHandle);
    vTaskDelay(fb ? 1 : 20);
  }
}

void decodeTask(void*) {
  static struct quirc_code code;   // large, kept off the task stack
  static struct quirc_data data;
  uint32_t seen = 0, attempt = 0, winStart = millis(), winCount = 0;
  uint64_t winSum = 0; uint32_t winMax = 0;
  uint32_t winOk = 0;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));
    if (xSemaphoreTake(camMx, pdMS_TO_TICKS(30)) != pdTRUE) continue;
    camera_fb_t* fb = slotFb;
    if (!fb || slotSeq == seen || fb->format != PIXFORMAT_GRAYSCALE || fb->width != W || fb->height != H) { xSemaphoreGive(camMx); continue; }
    seen = slotSeq;
    // Cycle: half size, centre crop, half size mirrored, whole frame. A defocused phone screen usually decodes at half size.
    const int kind = attempt++ % 4;
    const bool half = (kind == 0 || kind == 2), mirror = (kind == 2), full = (kind == 3);
    struct quirc* q = half ? qHalf : full ? qFull : qCrop;
    uint32_t t0 = micros();
    int w, h;
    uint8_t* img = quirc_begin(q, &w, &h);
    if (half) {
      const int ow = CROP / 2;
      for (int y = 0; y < H / 2; y++) {
        const uint8_t* a = fb->buf + (size_t)(2 * y) * W + CROP_X;
        const uint8_t* b = a + W;
        uint8_t* dst = img + (size_t)y * ow;
        for (int x = 0; x < ow; x++) {
          const int sx = mirror ? (ow - 1 - x) : x;
          dst[x] = (uint8_t)((a[2 * sx] + a[2 * sx + 1] + b[2 * sx] + b[2 * sx + 1] + 2) >> 2);
        }
      }
    } else {
      const int ow = full ? W : CROP, ox = full ? 0 : CROP_X;
      for (int y = 0; y < H; y++) memcpy(img + (size_t)y * ow, fb->buf + (size_t)y * W + ox, ow);
    }
    if ((int32_t)(viewUntil - millis()) > 0 && lastGray && xSemaphoreTake(viewMx, 0) == pdTRUE) {   // debug view only, and only with a viewer
      memcpy(lastGray, fb->buf, fb->len); lastW = fb->width; lastH = fb->height;
      xSemaphoreGive(viewMx);
    }
    esp_camera_fb_return(fb); slotFb = nullptr;   // the camera gets its buffer back before the slow part
    xSemaphoreGive(camMx);

    quirc_end(q);
    int n = quirc_count(q);
    stats.lastCandidates = n;
    stats.attempts++;
    const char* err = "no code in view";
    bool ok = false;
    for (int i = 0; i < n && !ok; i++) {
      quirc_extract(q, i, &code);
      quirc_decode_error_t e = quirc_decode(&code, &data);
      if (e == QUIRC_SUCCESS) {
        ok = true;
        stats.decoded++; if (full) stats.decodedFull++;
        stats.lastDecodeMs = millis(); winOk++;
        snprintf(stats.lastText, sizeof(stats.lastText), "%.*s", 24, reinterpret_cast<const char*>(data.payload));
        if (!resReady) {
          size_t len = data.payload_len < sizeof(resBuf) - 1 ? data.payload_len : sizeof(resBuf) - 1;
          memcpy(resBuf, data.payload, len); resBuf[len] = 0; resLen = len;
          resReady = true;
        }
      } else err = quirc_strerror(e);
    }
    if (!ok) snprintf(stats.lastError, sizeof(stats.lastError), "%s", err);
    uint32_t us = micros() - t0;
    winSum += us; winCount++; if (us > winMax) winMax = us;
    uint32_t now = millis();
    if (now - winStart >= WINDOW_MS) {
      stats.decodeMeanMs = winCount ? winSum / 1000.0f / winCount : 0;
      stats.decodeMaxMs = winMax / 1000.0f;
      Serial.printf("scan: %.1f fps, %u tries, decode mean %.0f ms max %.0f ms, ok %u, brightness %d, sharpness %d, last: %s\n",
                    stats.fps, (unsigned)winCount, stats.decodeMeanMs, stats.decodeMaxMs, (unsigned)winOk, stats.mean, stats.sharp, stats.lastError);
      if (stats.mean < 40) Serial.println("scan: image is very dark. Uncover the lens or add light.");
      else if (stats.lastCandidates > 0 && winOk == 0) Serial.println("scan: a QR pattern is in view but will not decode. Hold the phone flat, 15 to 20 cm away, brightness at maximum.");
      winStart = now; winSum = 0; winCount = 0; winMax = 0; winOk = 0;
    }
  }
}
}  // namespace

bool cameraStart() {
  camMx = xSemaphoreCreateMutex();
  viewMx = xSemaphoreCreateMutex();
  qCrop = quirc_new();
  qFull = quirc_new();
  qHalf = quirc_new();
  if (!camMx || !viewMx || !qCrop || !qFull || !qHalf || quirc_resize(qCrop, CROP, H) < 0 || quirc_resize(qFull, W, H) < 0 || quirc_resize(qHalf, CROP / 2, H / 2) < 0) {
    Serial.println("scanner: not enough memory for the decoder");
    return false;
  }
#ifdef NIRAMAYA_VIEW
  lastGray = static_cast<uint8_t*>(ps_malloc((size_t)W * H));
  lastGrayLen = lastGray ? (size_t)W * H : 0;
#endif
  xSemaphoreTake(camMx, portMAX_DELAY);
  bool ok = initLocked(CamMode::Scan);
  xSemaphoreGive(camMx);
  xTaskCreatePinnedToCore(decodeTask, "decode", DECODE_STACK, nullptr, 2, &decodeTaskHandle, 1);   // core 1: nothing else heavy runs there
  xTaskCreatePinnedToCore(grabTask, "grab", 4096, nullptr, 3, nullptr, 0);                          // core 0 with wifi and the app
  return ok;
}

bool cameraReadQr(std::string& out) {
  if (!resReady) return false;
  out.assign(resBuf, resLen);
  resReady = false;
  return true;
}

const CamStats& cameraStats() { return stats; }

void cameraViewTouch() { viewUntil = millis() + 3000; }

bool cameraSnapshotJpeg(uint8_t** jpeg, size_t* len) {
#ifdef NIRAMAYA_VIEW
  cameraViewTouch();
  if (!lastGray || !lastGrayLen || !lastW) return false;
  if (xSemaphoreTake(viewMx, pdMS_TO_TICKS(200)) != pdTRUE) return false;
  bool ok = fmt2jpg(lastGray, lastGrayLen, lastW, lastH, PIXFORMAT_GRAYSCALE, 50, jpeg, len);
  xSemaphoreGive(viewMx);
  return ok;
#else
  (void)jpeg; (void)len;
  return false;
#endif
}

bool cameraPhoto(uint8_t** jpeg, size_t* len) {
  xSemaphoreTake(camMx, portMAX_DELAY);        // the grab and decode tasks wait here, so the sensor is ours
  bool ok = false;
  if (initLocked(CamMode::Photo)) {
    for (int i = 0; i < 2; i++) { camera_fb_t* warm = esp_camera_fb_get(); if (warm) esp_camera_fb_return(warm); }  // let exposure settle
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb && fb->format == PIXFORMAT_JPEG) {
      *jpeg = static_cast<uint8_t*>(ps_malloc(fb->len));
      if (*jpeg) { memcpy(*jpeg, fb->buf, fb->len); *len = fb->len; ok = true; }
    }
    if (fb) esp_camera_fb_return(fb);
  }
  initLocked(CamMode::Scan);                   // back to scanning whatever happened
  xSemaphoreGive(camMx);
  return ok;
}
