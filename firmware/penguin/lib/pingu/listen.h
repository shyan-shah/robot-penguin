// Voice activity, laughter, and the beak.
//
// Ports of brain/audio.py (Segmenter, laugh_score) and brain/beak_sync.py
// (BeakDriver). test_host/ checks them against the Python on the same audio.
#pragma once
#include <cstdint>
#include "dsp.h"

namespace pingu {

// Energy VAD with an adaptive noise floor. push() one hop at a time; when an
// utterance ends it returns its length in samples and the audio is in seg().
class Segmenter {
 public:
  static constexpr int MAX_HOPS = 250;      // 4 s: enough for a taught word or a laugh
  static constexpr int PRE_HOPS = 18;       // int(0.3 s / 16 ms)
  static constexpr int HANG_HOPS = 40;      // int(0.65 s / 16 ms)
  static constexpr int MIN_HOPS = 15;       // int(0.25 s / 16 ms)
  static constexpr int START_HOPS = 3;
  static constexpr float START_DB = 10.0f, STOP_DB = 6.0f;

  // `buf` must hold MAX_HOPS * HOP floats (64 KB; put it in PSRAM on the robot)
  explicit Segmenter(float* buf) : buf_(buf) { reset(); }
  void reset();
  int push(const float* hop);               // 0, or samples in the finished utterance
  const float* seg() const { return buf_; }
  bool active() const { return active_; }
  float floor_db() const { return floor_; }

 private:
  float* buf_;
  float ring_[PRE_HOPS][HOP];
  int ring_n_ = 0, ring_head_ = 0;
  int seg_hops_ = 0, loud_ = 0, quiet_ = 0;
  bool active_ = false, have_floor_ = false;
  float floor_ = 0.0f;
};

// 0..1: how much an utterance looks like laughing rather than talking.
// `scratch` needs 2 * (n / HOP) floats.
float laugh_score(const float* x, int n, float* scratch);
constexpr float LAUGH_THRESHOLD = 0.5f;

// Speech loudness -> beak angle, rate limited to what an MG90S can follow.
class BeakDriver {
 public:
  static constexpr float BEAK_MAX = 28.0f, RATE_LIMIT_DPS = 420.0f;
  BeakDriver(int fs = FS, int frame = HOP, float attack = 0.012f, float release = 0.090f,
             float floor_db = -46.0f, float ceil_db = -12.0f);
  float push(const float* x, int n);        // next angle, degrees
  float push(const int16_t* x, int n);
  float close();
  float angle = 0.0f;

 private:
  float from_rms_(float rms);
  float slew_(float target);
  float dt_, a_att_, a_rel_, floor_db_, ceil_db_, env_ = 0.0f;
};

}  // namespace pingu
