// Hear music, find the beat, decide when the song has started and stopped.
//
// Line-for-line port of brain/music.py (BeatTracker + MusicWatcher), which is
// the reference: firmware/test_host/ runs both on the same audio and checks
// they agree. Change one, change the other, rerun the test.
#pragma once
#include <cstdint>
#include "dsp.h"

namespace pingu {

class BeatTracker {
 public:
  static constexpr int HISTORY = 500;        // int(8 s * 16000 / 256)
  static constexpr float MIN_BPM = 60.0f, MAX_BPM = 180.0f;

  BeatTracker();
  void reset();
  bool push(const float* hop);               // HOP samples; true if a beat landed
  float next_beat_in(float lead_s = 0.12f) const;   // <0 if no confident tempo
  const char* style() const;                 // "sway" / "bob" / "flap" / nullptr

  float bpm = 0.0f;                          // 0 = none yet
  float confidence = 0.0f;
  float t = 0.0f;                            // stream time, s
  uint32_t n_frames = 0, n_estimates = 0;

 private:
  void estimate_();
  bool beat_now_();
  float flux_[HISTORY];
  int n_flux_ = 0, head_ = 0;                // ring buffer
  float prev_mag_[FRAME / 2 + 1];
  bool have_prev_ = false;
  float last_beat_t_ = 0.0f;
  const float frame_dt_ = (float)HOP / FS;
};

enum class MusicEvent { None, Start, Stop };

class MusicWatcher {
 public:
  static constexpr float START_S = 4.0f, STOP_S = 3.0f;
  static constexpr float START_CONF = 0.4f, STOP_CONF = 0.2f;
  static constexpr float BPM_SPREAD = 3.0f, SILENT_DB = -55.0f, DROP_DB = 15.0f;
  static constexpr float MAX_GAPPY = 0.12f, ABOVE_FLOOR_DB = 12.0f;
  static constexpr int KEEP_START = 250;    // int(START_S / hop_s)
  static constexpr int KEEP_STOP = 187;     // int(STOP_S / hop_s)
  static constexpr int MAX_EST = 64;

  MusicWatcher();
  MusicEvent push(const float* hop);
  void reset();                             // keeps the room's noise floor
  bool on = false;
  BeatTracker bt;

 private:
  struct Est { float t, bpm, conf; };
  Est est_[MAX_EST];
  int n_est_ = 0;
  uint32_t n_seen_ = 0;
  float dbs_[KEEP_START];
  int n_dbs_ = 0, dbs_head_ = 0;
  uint8_t bad_[KEEP_STOP];
  int n_bad_ = 0, bad_head_ = 0, bad_sum_ = 0;
  bool have_floor_ = false, have_level_ = false;
  float floor_ = 0.0f, level_ = 0.0f;
};

}  // namespace pingu
