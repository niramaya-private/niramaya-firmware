#include "audio.h"

#include <driver/i2s.h>

#include "config.h"
#include "niramaya_core.h"
#include "pins.h"

namespace {
constexpr i2s_port_t PORT = I2S_NUM_0;
QueueHandle_t ready = nullptr;     // chunks waiting to be uploaded
QueueHandle_t freeList = nullptr;  // buffers nobody is using
TaskHandle_t task = nullptr;
volatile bool running = false;
volatile uint32_t dropped = 0;

void capture(void*) {
  static int32_t raw[512];
  for (;;) {
    if (!running) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
    int16_t* buf = nullptr;
    if (xQueueReceive(freeList, &buf, pdMS_TO_TICKS(50)) != pdTRUE) {      // uploads are behind: drop this 1.5 s, keep the clock honest
      size_t got;
      i2s_read(PORT, raw, sizeof(raw), &got, portMAX_DELAY);
      dropped = dropped + 1;
      continue;
    }
    size_t filled = 0;
    while (running && filled < niramaya::kChunkSamples) {
      size_t got = 0;
      i2s_read(PORT, raw, sizeof(raw), &got, portMAX_DELAY);
      size_t n = got / sizeof(int32_t);
      for (size_t i = 0; i < n && filled < niramaya::kChunkSamples; i++) buf[filled++] = (int16_t)(raw[i] >> 14);   // 24 bit sample to 16 bit with some gain
    }
    if (filled == niramaya::kChunkSamples) xQueueSend(ready, &buf, 0);
    else xQueueSend(freeList, &buf, 0);
  }
}
}  // namespace

bool audioBegin() {
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
  cfg.sample_rate = niramaya::kSampleRate;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 8;
  cfg.dma_buf_len = 256;
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = MIC_PIN_SCK;
  pins.ws_io_num = MIC_PIN_WS;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num = MIC_PIN_SD;
  if (i2s_driver_install(PORT, &cfg, 0, nullptr) != ESP_OK || i2s_set_pin(PORT, &pins) != ESP_OK) return false;
  ready = xQueueCreate(CHUNK_QUEUE, sizeof(int16_t*));
  freeList = xQueueCreate(CHUNK_QUEUE, sizeof(int16_t*));
  for (int i = 0; i < CHUNK_QUEUE; i++) {
    int16_t* b = static_cast<int16_t*>(ps_malloc(niramaya::kChunkBytes));
    if (!b) return false;
    xQueueSend(freeList, &b, 0);
  }
  xTaskCreatePinnedToCore(capture, "mic", 4096, nullptr, 3, &task, 1);
  return true;
}

void audioStart() { i2s_zero_dma_buffer(PORT); running = true; }
void audioStop() {
  running = false;
  int16_t* b;
  while (xQueueReceive(ready, &b, 0) == pdTRUE) xQueueSend(freeList, &b, 0);   // nothing recorded after a stop is ever sent
}
int16_t* audioTake() { int16_t* b = nullptr; return xQueueReceive(ready, &b, 0) == pdTRUE ? b : nullptr; }
void audioRelease(int16_t* chunk) { xQueueSend(freeList, &chunk, 0); }
uint32_t audioDropped() { return dropped; }
