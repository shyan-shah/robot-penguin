#include "voice_out.h"

#include <ESP_I2S.h>
#include <algorithm>
#include <LittleFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "ears.h"
#include "listen.h"
#include "pins.h"
#include "voice.h"

using namespace pingu;

namespace voice {

struct Req { int16_t line; int8_t mood, variant; };

static I2SClass amp;
static QueueHandle_t q_;
static volatile bool busy_ = false, stop_ = false;
static volatile float beak_ = 0.0f;
static volatile float volume_ = 1.0f;

static void out_block(int16_t* pcm, int n, BeakDriver& drv) {
  beak_ = drv.push(pcm, n);                    // beak follows what is about to play
  float v = volume_;
  if (v < 0.999f)
    for (int i = 0; i < n; i++) pcm[i] = (int16_t)(pcm[i] * v);
  amp.write((const uint8_t*)pcm, n * sizeof(int16_t));   // blocks: real-time pacing
}

static void play_line(int line, BeakDriver& drv) {
  char path[24];
  snprintf(path, sizeof path, "/voice/%d.adp", line);
  File f = LittleFS.open(path, "r");
  if (!f) { Serial.printf("[voice] missing %s (run tools/build_voice.py + uploadfs)\n", path); return; }
  char magic[4];
  uint32_t n = 0;
  if (f.read((uint8_t*)magic, 4) != 4 || memcmp(magic, "PGV1", 4) || f.read((uint8_t*)&n, 4) != 4) {
    f.close();
    return;
  }
  AdpcmDecoder dec;
  static uint8_t in[HOP / 2];
  static int16_t pcm[HOP];
  uint32_t done = 0;
  while (done < n && !stop_) {
    int bytes = f.read(in, sizeof in);
    if (bytes <= 0) break;
    dec.decode(in, bytes, pcm);
    int k = std::min<uint32_t>(bytes * 2, n - done);
    out_block(pcm, k, drv);
    done += k;
  }
  f.close();
}

static void play_squawk(int mood, int variant, BeakDriver& drv) {
  static Rng rng(esp_random());
  static Squawker sq;
  static int16_t pcm[HOP];
  sq.start((Mood)mood, variant, rng);
  int k;
  while (!stop_ && (k = sq.render(pcm, HOP)) > 0) out_block(pcm, k, drv);
}

static void task(void*) {
  static int16_t silence[HOP] = {0};
  for (;;) {
    Req r;
    xQueueReceive(q_, &r, portMAX_DELAY);
    busy_ = true;
    stop_ = false;
    ears::mute(true);                          // do not hear ourselves
    BeakDriver drv;
    if (r.mood >= 0) play_squawk(r.mood, r.variant, drv);
    if (r.line >= 0 && !stop_) {
      if (r.mood >= 0) for (int i = 0; i < 8; i++) amp.write((const uint8_t*)silence, sizeof silence);
      play_line(r.line, drv);
    }
    // flush the DMA buffers with silence and close the beak
    for (int i = 0; i < 6; i++) { amp.write((const uint8_t*)silence, sizeof silence); beak_ = drv.close(); }
    beak_ = 0.0f;
    if (uxQueueMessagesWaiting(q_) == 0) {
      vTaskDelay(pdMS_TO_TICKS(250));          // room echo dies away before we listen
      ears::mute(false);
      busy_ = false;
    }
  }
}

bool begin() {
  q_ = xQueueCreate(4, sizeof(Req));
  amp.setPins(PIN_AMP_BCLK, PIN_AMP_LRC, PIN_AMP_DIN);
  if (!amp.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) return false;
  xTaskCreatePinnedToCore(task, "voice", 6144, nullptr, 5, nullptr, 0);
  return true;
}

void say(int line, int mood, int variant) {
  Req r{(int16_t)line, (int8_t)mood, (int8_t)variant};
  if (line < 0 && mood < 0) return;
  busy_ = true;
  xQueueSend(q_, &r, 0);
}

void stop() {
  xQueueReset(q_);
  stop_ = true;
}

bool busy() { return busy_; }
float beak() { return beak_; }
void set_volume(float v) { volume_ = v < 0 ? 0 : v > 1 ? 1 : v; }

}  // namespace voice
