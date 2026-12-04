#include "listen.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace pingu {

// ---------------------------------------------------------------- Segmenter
void Segmenter::reset() {
  ring_n_ = ring_head_ = 0;
  seg_hops_ = loud_ = quiet_ = 0;
  active_ = false;
}

int Segmenter::push(const float* hop) {
  float db = hop_db(hop, HOP);
  if (!have_floor_) { floor_ = db; have_floor_ = true; }
  float a = db < floor_ + 3.0f ? 0.05f : 0.0005f;
  floor_ += a * (db - floor_);
  floor_ = std::max(floor_, -75.0f);

  if (!active_) {
    std::memcpy(ring_[ring_head_], hop, sizeof(float) * HOP);
    ring_head_ = (ring_head_ + 1) % PRE_HOPS;
    if (ring_n_ < PRE_HOPS) ring_n_++;
    loud_ = db > floor_ + START_DB ? loud_ + 1 : 0;
    if (loud_ >= START_HOPS) {
      // the utterance starts with the preroll, oldest hop first
      int start = (ring_head_ - ring_n_ + PRE_HOPS) % PRE_HOPS;
      for (int i = 0; i < ring_n_; i++)
        std::memcpy(buf_ + i * HOP, ring_[(start + i) % PRE_HOPS], sizeof(float) * HOP);
      seg_hops_ = ring_n_;
      active_ = true;
      quiet_ = 0;
    }
    return 0;
  }

  std::memcpy(buf_ + seg_hops_ * HOP, hop, sizeof(float) * HOP);
  seg_hops_++;
  quiet_ = db < floor_ + STOP_DB ? quiet_ + 1 : 0;
  if (quiet_ >= HANG_HOPS || seg_hops_ >= MAX_HOPS) {
    int keep = seg_hops_ - std::min(quiet_, HANG_HOPS) + 4;
    if (keep > seg_hops_) keep = seg_hops_;
    reset();
    if (keep < MIN_HOPS) return 0;
    return keep * HOP;
  }
  return 0;
}

// -------------------------------------------------------------- laugh_score
static float pct(float* v, int n, float q) {
  std::sort(v, v + n);
  float pos = q / 100.0f * (n - 1);
  int i = (int)pos;
  if (i >= n - 1) return v[n - 1];
  return v[i] + (v[i + 1] - v[i]) * (pos - i);
}

float laugh_score(const float* x, int len, float* scratch) {
  const int n = len / HOP;
  const float dur = (float)len / FS;
  if (n < 16 || dur > 6.0f) return 0.0f;
  float* env = scratch;
  float* tmp = scratch + n;
  for (int i = 0; i < n; i++) env[i] = hop_db(x + i * HOP, HOP);
  std::memcpy(tmp, env, sizeof(float) * n);
  float hi = pct(tmp, n, 90.0f);
  float lo = pct(tmp, n, 15.0f);              // tmp is sorted already; pct re-sorts cheaply
  float depth = hi - lo;
  if (depth < 12.0f) return 0.0f;
  double mean = 0.0;
  for (int i = 0; i < n; i++) {
    env[i] = std::min(std::max(env[i], lo), hi) - lo;
    mean += env[i];
  }
  mean /= n;
  double var = 0.0;
  for (int i = 0; i < n; i++) { env[i] -= (float)mean; var += (double)env[i] * env[i]; }
  if (std::sqrt(var / n) < 1e-6) return 0.0f;
  // autocorrelation, normalised; only the lags we look at are needed
  auto ac = [&](int lag) {
    double s = 0.0;
    for (int i = 0; i + lag < n; i++) s += (double)env[i] * env[i + lag];
    return s;
  };
  const double a0 = ac(0) + 1e-9;
  const float rate = (float)FS / HOP;
  const int lag_lo = (int)(rate / 7.5f), lag_hi = (int)(rate / 3.5f) + 1;
  if (lag_hi >= n) return 0.0f;
  int k = lag_lo;
  double best = -1e30;
  for (int lag = lag_lo; lag < lag_hi; lag++) {
    double v = ac(lag) / a0;
    if (v > best) { best = v; k = lag; }
  }
  float periodicity = (float)best;
  float second = 2 * k < n ? (float)(ac(2 * k) / a0) : 0.0f;
  int bursts = 0;
  for (int i = 1; i < n; i++) bursts += (env[i] > 0) && (env[i - 1] <= 0);
  if (bursts < 3) return 0.0f;
  float s = 0.6f * periodicity + 0.4f * std::max(0.0f, second);
  s *= std::min(1.0f, depth / 20.0f);
  return std::max(0.0f, std::min(1.0f, (s - 0.15f) / 0.45f));
}

// --------------------------------------------------------------- BeakDriver
BeakDriver::BeakDriver(int fs, int frame, float attack, float release, float floor_db,
                       float ceil_db)
    : dt_((float)frame / fs), a_att_(std::exp(-dt_ / attack)), a_rel_(std::exp(-dt_ / release)),
      floor_db_(floor_db), ceil_db_(ceil_db) {}

float BeakDriver::from_rms_(float rms) {
  float db = 20.0f * std::log10(std::max(rms, 1e-6f));
  float u = (db - floor_db_) / (ceil_db_ - floor_db_);
  u = std::max(0.0f, std::min(1.0f, u));
  float a = u > env_ ? a_att_ : a_rel_;
  env_ = a * env_ + (1.0f - a) * u;
  return slew_(BEAK_MAX * std::pow(env_, 0.7f));
}

float BeakDriver::push(const float* x, int n) {
  double acc = 0.0;
  for (int i = 0; i < n; i++) acc += (double)x[i] * x[i];
  return from_rms_(n ? (float)std::sqrt(acc / n) : 0.0f);
}

float BeakDriver::push(const int16_t* x, int n) {
  double acc = 0.0;
  for (int i = 0; i < n; i++) { double v = x[i] / 32768.0; acc += v * v; }
  return from_rms_(n ? (float)std::sqrt(acc / n) : 0.0f);
}

float BeakDriver::slew_(float target) {
  float step = RATE_LIMIT_DPS * dt_;
  float d = target - angle;
  angle += std::max(-step, std::min(step, d));
  return angle;
}

float BeakDriver::close() {
  env_ = 0.0f;
  return slew_(0.0f);
}

}  // namespace pingu
