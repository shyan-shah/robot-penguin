#include "ears.h"

#include <ESP_I2S.h>
#include <esp32-hal-sr.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/stream_buffer.h>
#include <esp_heap_caps.h>
#include <new>

#include "beat.h"
#include "intents.h"
#include "learn.h"
#include "listen.h"
#include "pins.h"

using namespace pingu;

namespace ears {

static I2SClass mic;
static QueueHandle_t events_;
static StreamBufferHandle_t audio_;       // int16 samples for the analysis task
static volatile bool muted_ = false;
static volatile bool want_teach_ = false, want_abort_ = false, want_forget_ = false;
static volatile bool words_dirty_ = false;
static volatile float beat_in_ = -1.0f, beat_at_ = 0.0f;
static volatile uint32_t last_command_ms_ = 0;
static sr_cmd_t* cmds_ = nullptr;

// Owned by the analysis task. Big buffers go to PSRAM.
static WordBank* words_ = nullptr;
static SemaphoreHandle_t words_lock_;

static void post(EventType t, int a = 0, float f = 0.0f) {
  Event e{t, (int16_t)a, f};
  xQueueSend(events_, &e, 0);
}

// ------------------------------------------------------------- recogniser
// ESP-SR pulls audio through this callback. We read the mic once and hand the
// same samples to the analysis task, so both hear exactly the same thing.
static esp_err_t fill(void*, void* out, size_t len, size_t* bytes_read, uint32_t) {
  size_t n = mic.readBytes((char*)out, len);
  if (muted_) {
    // While the penguin talks, everyone hears silence: otherwise it would
    // recognise "Pingu" in its own lines and answer itself.
    memset(out, 0, n);
  } else {
    xStreamBufferSend(audio_, out, n, 0);       // drops if the analyser is behind
  }
  *bytes_read = n;
  return ESP_OK;
}

static void on_sr(void*, sr_event_t event, int command_id, int) {
  switch (event) {
    case SR_EVENT_COMMAND:
      last_command_ms_ = millis();
      post(EV_COMMAND, command_id);
      sr_set_mode(SR_MODE_COMMAND);             // keep listening for the name
      break;
    case SR_EVENT_TIMEOUT:
    case SR_EVENT_WAKEWORD:                     // "Hi ESP" also works, as a backup
    case SR_EVENT_WAKEWORD_CHANNEL:
      sr_set_mode(SR_MODE_COMMAND);
      break;
    default:
      break;
  }
}

// --------------------------------------------------------------- analysis
static void analysis_task(void*) {
  static MusicWatcher music;
  float* segbuf = (float*)heap_caps_malloc(Segmenter::MAX_HOPS * HOP * sizeof(float), MALLOC_CAP_SPIRAM);
  float* scratch = (float*)heap_caps_malloc(2 * Segmenter::MAX_HOPS * sizeof(float), MALLOC_CAP_SPIRAM);
  const int max_rows = Segmenter::MAX_HOPS;
  float* feats = (float*)heap_caps_malloc(max_rows * Mfcc::N_CEP * sizeof(float), MALLOC_CAP_SPIRAM);
  static Segmenter seg(segbuf);
  static Mfcc mfcc;
  static int16_t pcm[HOP];
  static float hop[HOP];
  bool teaching = false;
  uint32_t teach_started = 0;

  for (;;) {
    size_t got = 0;
    while (got < sizeof(pcm))
      got += xStreamBufferReceive(audio_, (uint8_t*)pcm + got, sizeof(pcm) - got, portMAX_DELAY);
    for (int i = 0; i < HOP; i++) hop[i] = pcm[i] / 32768.0f;

    if (want_forget_) {
      xSemaphoreTake(words_lock_, portMAX_DELAY);
      words_->forget_all();
      xSemaphoreGive(words_lock_);
      want_forget_ = false;
      words_dirty_ = true;
    }
    if (want_teach_) {
      xSemaphoreTake(words_lock_, portMAX_DELAY);
      words_->begin();
      xSemaphoreGive(words_lock_);
      teaching = true; teach_started = millis(); want_teach_ = false; seg.reset();
    }
    if (want_abort_ || (teaching && millis() - teach_started > 25000)) {
      xSemaphoreTake(words_lock_, portMAX_DELAY);
      words_->abort();
      xSemaphoreGive(words_lock_);
      if (teaching && !want_abort_) post(EV_TAUGHT, -1);   // timed out
      teaching = false; want_abort_ = false;
    }

    // --- music
    MusicEvent me = music.push(hop);
    if (me == MusicEvent::Start) {
      const char* st = music.bt.style();
      int d = 0;
      for (int i = 1; i < 4; i++) if (st && !strcmp(st, DANCE_NAMES[i])) d = i;
      post(EV_MUSIC_START, d, music.bt.bpm);
    } else if (me == MusicEvent::Stop) {
      post(EV_MUSIC_STOP);
    }
    beat_in_ = music.on ? music.bt.next_beat_in(0.12f) : -1.0f;
    beat_at_ = millis() / 1000.0f;

    // --- utterances
    int len = seg.push(hop);
    if (!len || music.on) continue;             // while music plays, it is not people
    int rows = mfcc.compute(seg.seg(), len, feats, max_rows);

    if (teaching) {
      xSemaphoreTake(words_lock_, portMAX_DELAY);
      int takes = words_->add(feats, rows);
      int w = takes >= WordBank::PER_WORD ? (words_->n_words() >= WordBank::MAX_WORDS ? -2 : words_->commit()) : 0;
      xSemaphoreGive(words_lock_);
      post(EV_TAKE, takes);
      if (takes >= WordBank::PER_WORD) {
        teaching = false;
        if (w >= 0) words_dirty_ = true;
        post(EV_TAUGHT, w);
      }
      continue;
    }

    if (laugh_score(seg.seg(), len, scratch) >= LAUGH_THRESHOLD) {
      post(EV_LAUGH);
      continue;
    }
    // A phrase the recogniser already understood is not a taught word.
    if (millis() - last_command_ms_ < 2500) continue;
    xSemaphoreTake(words_lock_, portMAX_DELAY);
    int w = words_->n_words() ? words_->match(feats, rows) : -1;
    xSemaphoreGive(words_lock_);
    if (w >= 0) post(EV_WORD, w);
  }
}

// ------------------------------------------------------------------ setup
bool begin() {
  events_ = xQueueCreate(16, sizeof(Event));
  audio_ = xStreamBufferCreate(16000 * 2, HOP * 2);          // 1 s of int16
  words_lock_ = xSemaphoreCreateMutex();
  words_ = (WordBank*)heap_caps_calloc(1, sizeof(WordBank), MALLOC_CAP_SPIRAM);
  if (!events_ || !audio_ || !words_ || !words_lock_) return false;
  new (words_) WordBank();

  // INMP441: 24-bit samples in 32-bit slots, left channel (L/R pin to GND).
  mic.setTimeout(1000);
  mic.setPins(PIN_MIC_BCLK, PIN_MIC_WS, -1, PIN_MIC_SD);
  if (!mic.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT))
    return false;
  mic.configureRX(16000, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO, I2S_RX_TRANSFORM_32_TO_16);

  xTaskCreatePinnedToCore(analysis_task, "listen", 8192, nullptr, 4, nullptr, 0);

  cmds_ = (sr_cmd_t*)heap_caps_calloc(N_PHRASES, sizeof(sr_cmd_t), MALLOC_CAP_SPIRAM);
  for (int i = 0; i < N_PHRASES; i++) {
    cmds_[i].command_id = PHRASES[i].intent;
    strncpy(cmds_[i].str, PHRASES[i].text, SR_CMD_STR_LEN_MAX - 1);
  }
  // Start straight in command mode: every phrase begins with "pingu", so the
  // name itself is the wake word. Timeouts just restart command mode.
  esp_err_t err = sr_start(fill, nullptr, SR_CHANNELS_MONO, SR_MODE_COMMAND, "M",
                           cmds_, N_PHRASES, on_sr, nullptr);
  return err == ESP_OK;
}

bool poll(Event* ev) { return xQueueReceive(events_, ev, 0) == pdTRUE; }

void mute(bool on) {
  muted_ = on;
  if (!on) xStreamBufferReset(audio_);
}

void teach_begin() { want_teach_ = true; }
void teach_abort() { want_abort_ = true; }
void forget_words() { want_forget_ = true; }
int n_words() { return words_ ? words_->n_words() : 0; }

float beat_in(float lead_s) {
  float b = beat_in_;
  if (b < 0) return -1.0f;
  float since = millis() / 1000.0f - beat_at_;
  float r = b + 0.12f - lead_s - since;
  return r > 0 ? r : 0.0f;
}

bool words_dirty() { return words_dirty_; }

size_t words_save(uint8_t* out, size_t cap) {
  xSemaphoreTake(words_lock_, portMAX_DELAY);
  size_t n = words_->serialize(out, cap);
  xSemaphoreGive(words_lock_);
  if (n) words_dirty_ = false;
  return n;
}

bool words_load(const uint8_t* in, size_t len) {
  xSemaphoreTake(words_lock_, portMAX_DELAY);
  bool ok = words_->deserialize(in, len);
  xSemaphoreGive(words_lock_);
  return ok;
}

}  // namespace ears
