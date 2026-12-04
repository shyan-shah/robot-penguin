#include "beat.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace pingu {

BeatTracker::BeatTracker() { reset(); }

void BeatTracker::reset() {
  n_flux_ = head_ = 0;
  have_prev_ = false;
  bpm = confidence = t = last_beat_t_ = 0.0f;
  n_frames = n_estimates = 0;
}

bool BeatTracker::push(const float* hop) {
  // Same as music.py: one hop, zero-padded to the frame, Hann window, rfft.
  static float frame[FRAME];
  static float mag[FRAME / 2 + 1];
  static float scratch[2 * FRAME];
  std::memcpy(frame, hop, sizeof(float) * HOP);
  std::memset(frame + HOP, 0, sizeof(float) * (FRAME - HOP));
  magnitude_spectrum(frame, FRAME, mag, scratch);
  if (!have_prev_) {
    std::memcpy(prev_mag_, mag, sizeof(mag));
    have_prev_ = true;
    return false;
  }
  double flux = 0.0;
  for (int k = 0; k <= FRAME / 2; k++) {
    float d = mag[k] - prev_mag_[k];
    if (d > 0) flux += d;
  }
  std::memcpy(prev_mag_, mag, sizeof(mag));
  flux_[head_] = (float)flux;
  head_ = (head_ + 1) % HISTORY;
  if (n_flux_ < HISTORY) n_flux_++;
  t += frame_dt_;
  n_frames++;
  if (n_flux_ >= 64 && n_frames % 16 == 0) {
    estimate_();
    n_estimates++;
  }
  return beat_now_();
}

static float interp_at(const float* ac, int n, float lag) {
  // numpy.interp(lag, arange(n), ac, right=0): clamps on the left, 0 past the end
  if (lag <= 0) return ac[0];
  if (lag > n - 1) return 0.0f;
  int i = (int)lag;
  if (i >= n - 1) return ac[n - 1];
  float u = lag - i;
  return ac[i] + (ac[i + 1] - ac[i]) * u;
}

void BeatTracker::estimate_() {
  static float f[HISTORY];
  static float ac[HISTORY];
  const int n = n_flux_;
  int start = (head_ - n + HISTORY) % HISTORY;
  double mean = 0.0;
  for (int i = 0; i < n; i++) { f[i] = flux_[(start + i) % HISTORY]; mean += f[i]; }
  mean /= n;
  double var = 0.0;
  for (int i = 0; i < n; i++) { f[i] -= (float)mean; var += (double)f[i] * f[i]; }
  float sd = (float)std::sqrt(var / n);
  if (sd < 1e-6f) { confidence = 0.0f; return; }
  for (int i = 0; i < n; i++) f[i] /= sd;
  for (int lag = 0; lag < n; lag++) {
    double s = 0.0;
    for (int i = 0; i + lag < n; i++) s += (double)f[i] * f[i + lag];
    ac[lag] = (float)s;
  }
  float a0 = ac[0] + 1e-9f;
  for (int lag = 0; lag < n; lag++) ac[lag] /= a0;

  const float lag0 = 60.0f / (MIN_BPM * frame_dt_);
  if (lag0 >= n - 1) return;
  float best_s = -1e30f, best_bpm = 0.0f, best_lag = 1.0f;
  for (float b = MIN_BPM; b < MAX_BPM + 0.5f - 1e-4f; b += 0.5f) {
    float lag = 60.0f / (b * frame_dt_);
    float score = interp_at(ac, n, lag) + 0.5f * interp_at(ac, n, 2 * lag) +
                  0.33f * interp_at(ac, n, 3 * lag) + 0.5f * interp_at(ac, n, 0.5f * lag);
    float lp = std::log2(b / 120.0f) / 0.7f;
    float prior = std::exp(-0.5f * lp * lp);
    if (score * prior > best_s) { best_s = score * prior; best_bpm = b; best_lag = lag; }
  }
  float nb = best_bpm;
  int k = std::max(1, (int)std::lround(best_lag));
  confidence = std::max(0.0f, std::min(1.0f, interp_at(ac, n, best_lag) * 3.0f));
  while (nb < 85.0f) nb *= 2.0f;
  while (nb > 170.0f) nb /= 2.0f;
  if (bpm == 0.0f || std::fabs(nb - bpm) > 0.06f * bpm) bpm = nb;
  else bpm = 0.75f * bpm + 0.25f * nb;
  // phase: strongest onset in the last period
  int len = k <= n ? k : n;
  int off = 0;
  float mx = -1e30f;
  for (int i = 0; i < len; i++) {
    float v = f[n - len + i];
    if (v > mx) { mx = v; off = i; }
  }
  last_beat_t_ = t - (len - 1 - off) * frame_dt_;
}

bool BeatTracker::beat_now_() {
  if (bpm == 0.0f || confidence < 0.25f) return false;
  float period = 60.0f / bpm;
  float since = t - last_beat_t_;
  if (since >= period) {
    last_beat_t_ += period * std::floor(since / period);
    return true;
  }
  return false;
}

float BeatTracker::next_beat_in(float lead_s) const {
  if (bpm == 0.0f || confidence < 0.25f) return -1.0f;
  float period = 60.0f / bpm;
  float since = t - last_beat_t_;
  float r = period - std::fmod(since, period) - lead_s;
  return r > 0 ? r : 0.0f;
}

const char* BeatTracker::style() const {
  if (bpm == 0.0f) return nullptr;
  if (bpm < 100) return "sway";
  if (bpm < 124) return "bob";
  return "flap";
}

// ------------------------------------------------------------------ watcher
MusicWatcher::MusicWatcher() { reset(); have_floor_ = false; }

void MusicWatcher::reset() {
  bt.reset();
  on = false;
  n_est_ = 0;
  n_seen_ = 0;
  n_dbs_ = dbs_head_ = 0;
  n_bad_ = bad_head_ = bad_sum_ = 0;
  have_level_ = false;
}

static float percentile(float* v, int n, float q) {   // numpy 'linear'
  std::sort(v, v + n);
  float pos = q / 100.0f * (n - 1);
  int i = (int)pos;
  if (i >= n - 1) return v[n - 1];
  return v[i] + (v[i + 1] - v[i]) * (pos - i);
}

MusicEvent MusicWatcher::push(const float* hop) {
  bt.push(hop);
  const float t = bt.t;
  const float db = hop_db(hop, HOP);
  if (bt.n_estimates != n_seen_) {
    if (n_est_ == MAX_EST) { std::memmove(est_, est_ + 1, sizeof(Est) * (MAX_EST - 1)); n_est_--; }
    est_[n_est_++] = {t, bt.bpm, bt.confidence};
    n_seen_ = bt.n_estimates;
  }
  int drop = 0;
  while (drop < n_est_ && t - est_[drop].t > START_S) drop++;
  if (drop) { std::memmove(est_, est_ + drop, sizeof(Est) * (n_est_ - drop)); n_est_ -= drop; }

  if (!have_floor_) { floor_ = db; have_floor_ = true; }
  floor_ += (db < floor_ + 3.0f ? 0.05f : 0.0005f) * (db - floor_);

  if (!on) {
    dbs_[dbs_head_] = db;
    dbs_head_ = (dbs_head_ + 1) % KEEP_START;
    if (n_dbs_ < KEEP_START) n_dbs_++;
    float span = n_est_ > 1 ? est_[n_est_ - 1].t - est_[0].t : 0.0f;
    if (span >= START_S - 0.5f && n_dbs_ == KEEP_START) {
      double mb = 0.0;
      float cmin = 1e9f;
      for (int i = 0; i < n_est_; i++) { mb += est_[i].bpm; cmin = std::min(cmin, est_[i].conf); }
      mb /= n_est_;
      double vb = 0.0;
      for (int i = 0; i < n_est_; i++) vb += (est_[i].bpm - mb) * (est_[i].bpm - mb);
      float sb = (float)std::sqrt(vb / n_est_);
      static float tmp[KEEP_START];
      std::memcpy(tmp, dbs_, sizeof(tmp));
      float p90 = percentile(tmp, KEEP_START, 90.0f);    // sorts tmp
      float med = percentile(tmp, KEEP_START, 50.0f);
      int quiet = 0;
      for (int i = 0; i < KEEP_START; i++) quiet += dbs_[i] < p90 - DROP_DB;
      float gappy = (float)quiet / KEEP_START;
      bool loud = med >= floor_ + ABOVE_FLOOR_DB;
      if (cmin >= START_CONF && sb <= BPM_SPREAD && gappy <= MAX_GAPPY && loud) {
        on = true;
        n_bad_ = bad_head_ = bad_sum_ = 0;
        return MusicEvent::Start;
      }
    }
    return MusicEvent::None;
  }

  if (!have_level_) { level_ = db; have_level_ = true; }
  bool bad = db < SILENT_DB || db < level_ - DROP_DB || bt.confidence < STOP_CONF;
  if (!bad) level_ += 0.02f * (db - level_);
  if (n_bad_ == KEEP_STOP) bad_sum_ -= bad_[bad_head_];
  else n_bad_++;
  bad_[bad_head_] = bad;
  bad_sum_ += bad;
  bad_head_ = (bad_head_ + 1) % KEEP_STOP;
  if (n_bad_ == KEEP_STOP && bad_sum_ >= 0.5f * KEEP_STOP) {
    reset();
    return MusicEvent::Stop;
  }
  return MusicEvent::None;
}

}  // namespace pingu
