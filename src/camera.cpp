#include "camera.h"

#include <esp_camera.h>

#include "pins.h"
#include "quirc/quirc.h"

namespace {
CamMode current = CamMode::Scan;
bool up = false;
struct quirc* decoder = nullptr;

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
  c.grab_mode = CAMERA_GRAB_LATEST;
  if (mode == CamMode::Scan) {            // QR codes decode best from a grey image around 320 by 240
    c.pixel_format = PIXFORMAT_GRAYSCALE;
    c.frame_size = FRAMESIZE_QVGA;
    c.fb_count = 1;
  } else {                                // a document photo: JPEG at 1600 by 1200 stays under the 3 MB upload limit
    c.pixel_format = PIXFORMAT_JPEG;
    c.frame_size = FRAMESIZE_UXGA;
    c.jpeg_quality = 12;
    c.fb_count = 2;
  }
  return c;
}
}  // namespace

bool cameraBegin(CamMode mode) {
  if (up && current == mode) return true;
  if (up) { esp_camera_deinit(); up = false; }
  camera_config_t c = config(mode);
  if (esp_camera_init(&c) != ESP_OK) { Serial.println("camera init failed, check the pin map in include/pins.h"); return false; }
  up = true;
  current = mode;
  if (mode == CamMode::Scan && !decoder) decoder = quirc_new();
  return mode == CamMode::Photo || decoder != nullptr;
}

bool cameraReadQr(std::string& out) {
  if (!cameraBegin(CamMode::Scan)) return false;
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) return false;
  bool found = false;
  if (quirc_resize(decoder, fb->width, fb->height) >= 0) {
    int w, h;
    uint8_t* image = quirc_begin(decoder, &w, &h);
    memcpy(image, fb->buf, (size_t)w * h);
    quirc_end(decoder);
    for (int i = 0; i < quirc_count(decoder) && !found; i++) {
      struct quirc_code code;
      struct quirc_data data;
      quirc_extract(decoder, i, &code);
      if (quirc_decode(&code, &data) == QUIRC_SUCCESS) {
        out.assign(reinterpret_cast<const char*>(data.payload), data.payload_len);
        found = true;
      }
    }
  }
  esp_camera_fb_return(fb);
  return found;
}

bool cameraPhoto(uint8_t** jpeg, size_t* len) {
  if (!cameraBegin(CamMode::Photo)) return false;
  for (int i = 0; i < 2; i++) { camera_fb_t* warm = esp_camera_fb_get(); if (warm) esp_camera_fb_return(warm); }  // let exposure settle
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb || fb->format != PIXFORMAT_JPEG) { if (fb) esp_camera_fb_return(fb); return false; }
  *jpeg = static_cast<uint8_t*>(ps_malloc(fb->len));
  if (!*jpeg) { esp_camera_fb_return(fb); return false; }
  memcpy(*jpeg, fb->buf, fb->len);
  *len = fb->len;
  esp_camera_fb_return(fb);
  return true;
}
