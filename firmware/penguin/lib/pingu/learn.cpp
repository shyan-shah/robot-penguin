#include "learn.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace pingu {

// =================================================================== Learner
void Learner::configure(int n_ctx, const uint8_t* n_opts, uint32_t vocab_hash) {
  n_ctx_ = std::min(n_ctx, MAX_CTX);
  vocab_ = vocab_hash;
  for (int c = 0; c < MAX_CTX; c++) {
    n_opt_[c] = c < n_ctx_ ? std::min<int>(n_opts[c], MAX_OPT) : 0;
    forget(c);
  }
}

void Learner::set_options(int ctx, int n_opt) {
  if (ctx < 0 || ctx >= MAX_CTX) return;
  if (ctx >= n_ctx_) n_ctx_ = ctx + 1;
  n_opt_[ctx] = (uint8_t)std::min(n_opt, MAX_OPT);
  forget(ctx);
}

void Learner::forget(int ctx) {
  for (int o = 0; o < MAX_OPT; o++) arms_[ctx][o] = {0.0f, 0.0f, 0.0f};
  last_[ctx] = -1;
}

int Learner::choose(int ctx, Rng& rng) {
  const int n = n_opt_[ctx];
  if (n <= 1) return 0;
  // Thompson sampling: draw a plausible value for each option from what is
  // known about it, play the best draw. Little evidence = wide draws = it
  // still gets tried; lots of good evidence = narrow, high draws = it wins.
  float best = -1e30f, second = -1e30f;
  int bi = 0, si = 0;
  for (int o = 0; o < n; o++) {
    const Arm& a = arms_[ctx][o];
    float pm = (PRIOR_MEAN + a.n * a.mean) / (1.0f + a.n);
    float sd = PRIOR_SD / std::sqrt(1.0f + a.n);
    float s = pm + sd * rng.normal();
    if (s > best) { second = best; si = bi; best = s; bi = o; }
    else if (s > second) { second = s; si = o; }
  }
  // A penguin that says the same line twice in a row sounds broken, so a near
  // tie with the last choice goes to the runner-up.
  if (bi == last_[ctx] && best - second < 0.15f) bi = si;
  last_[ctx] = (int8_t)bi;
  return bi;
}

void Learner::reward(int ctx, int opt, float r) {
  if (ctx < 0 || ctx >= n_ctx_ || opt < 0 || opt >= n_opt_[ctx]) return;
  // Running average with a capped count: exact for the first N_CAP tries, then
  // an exponential average over roughly the last N_CAP. Capping the count also
  // caps confidence, so a long-standing favourite can still be overtaken.
  Arm& a = arms_[ctx][opt];
  a.n = std::min(a.n + 1.0f, N_CAP);
  float d = r - a.mean;
  a.mean += d / a.n;
  a.m2 += d * (r - a.mean);
}

int Learner::best(int ctx) const {
  int bi = -1;
  float bm = -1e30f;
  for (int o = 0; o < n_opt_[ctx]; o++) {
    const Arm& a = arms_[ctx][o];
    if (a.n > 0.0f && a.mean > bm) { bm = a.mean; bi = o; }
  }
  return bi;
}

size_t Learner::serialize(uint8_t* out, size_t cap) const {
  size_t need = 10;
  for (int c = 0; c < n_ctx_; c++) need += 2 + n_opt_[c] * 12;
  if (need > cap) return 0;
  uint8_t* p = out;
  std::memcpy(p, "PGL1", 4); p += 4;
  std::memcpy(p, &vocab_, 4); p += 4;
  uint16_t nc = (uint16_t)n_ctx_;
  std::memcpy(p, &nc, 2); p += 2;
  for (int c = 0; c < n_ctx_; c++) {
    *p++ = n_opt_[c];
    *p++ = (uint8_t)last_[c];
    std::memcpy(p, arms_[c], n_opt_[c] * sizeof(Arm));
    p += n_opt_[c] * sizeof(Arm);
  }
  return (size_t)(p - out);
}

bool Learner::deserialize(const uint8_t* in, size_t len) {
  if (len < 10 || std::memcmp(in, "PGL1", 4)) return false;
  uint32_t v;
  std::memcpy(&v, in + 4, 4);
  if (v != vocab_) return false;           // different commands or options
  uint16_t nc;
  std::memcpy(&nc, in + 8, 2);
  if (nc > MAX_CTX) return false;
  const uint8_t* p = in + 10;
  const uint8_t* end = in + len;
  int fixed = n_ctx_;
  for (int c = 0; c < nc; c++) {
    if (p + 2 > end) return false;
    int no = *p++;
    int8_t last = (int8_t)*p++;
    if (no > MAX_OPT || p + no * sizeof(Arm) > end) return false;
    if (c < fixed && no != n_opt_[c]) return false;
    n_opt_[c] = (uint8_t)no;
    last_[c] = last;
    std::memcpy(arms_[c], p, no * sizeof(Arm));
    p += no * sizeof(Arm);
  }
  if (nc > n_ctx_) n_ctx_ = nc;
  return true;
}

// ============================================================ ReactionWindow
float reaction_score(bool laughter, bool touched, bool kept_talking, bool repeated) {
  float s = 0.0f;
  if (laughter) s += 0.8f;
  if (touched) s += 0.4f;
  if (kept_talking) s += 0.3f;
  if (repeated) s -= 0.6f;
  return std::max(-1.0f, std::min(1.0f, s));
}

void ReactionWindow::open(int ctx, int opt, float now) {
  open_ = true;
  laughter_ = touched_ = false;
  ctx_ = ctx;
  opt_ = opt;
  t_ = now;
}

Reward ReactionWindow::close_(float now, int next_ctx) {
  Reward r;
  if (!open_) return r;
  float gap = now - t_;
  r.valid = true;
  r.ctx = ctx_;
  r.opt = opt_;
  r.laughter = laughter_;
  r.touched = touched_;
  r.repeated = next_ctx == ctx_ && gap < REPEAT_S;
  r.kept_talking = next_ctx >= 0 && next_ctx != ctx_ && gap < KEEP_TALKING_S;
  r.amount = reaction_score(r.laughter, r.touched, r.kept_talking, r.repeated);
  open_ = false;
  return r;
}

Reward ReactionWindow::next(int ctx, float now) { return close_(now, ctx); }

Reward ReactionWindow::tick(float now) {
  if (open_ && now - t_ > WINDOW_S) return close_(now, -1);
  return Reward();
}

// ====================================================================== Mfcc
static float hz_to_mel(float f) { return 2595.0f * std::log10(1.0f + f / 700.0f); }
static float mel_to_hz(float m) { return 700.0f * (std::pow(10.0f, m / 2595.0f) - 1.0f); }

Mfcc::Mfcc() {
  float lo = hz_to_mel(60.0f), hi = hz_to_mel(7600.0f);
  float edges[N_MEL + 2];
  for (int i = 0; i < N_MEL + 2; i++)
    edges[i] = mel_to_hz(lo + (hi - lo) * i / (N_MEL + 1)) * FRAME / FS;   // in bins
  for (int m = 0; m < N_MEL; m++) { fb_lo_[m] = edges[m]; fb_c_[m] = edges[m + 1]; fb_hi_[m] = edges[m + 2]; }
  for (int k = 0; k < N_CEP; k++)
    for (int m = 0; m < N_MEL; m++)
      dct_[k][m] = std::cos(PI_F * k * (m + 0.5f) / N_MEL) * std::sqrt(2.0f / N_MEL);
}

int Mfcc::compute(const float* x, int n, float* out, int max_rows) {
  static float frame[FRAME], mag[FRAME / 2 + 1], scratch[2 * FRAME];
  int rows = std::min(n / HOP, max_rows);
  for (int r = 0; r < rows; r++) {
    int start = r * HOP - (FRAME - HOP) / 2;
    for (int i = 0; i < FRAME; i++) {
      int j = start + i;
      frame[i] = (j >= 0 && j < n) ? x[j] : 0.0f;
    }
    magnitude_spectrum(frame, FRAME, mag, scratch);
    float logmel[N_MEL];
    for (int m = 0; m < N_MEL; m++) {
      double e = 0.0;
      int k0 = (int)std::ceil(fb_lo_[m]), k1 = (int)std::floor(fb_hi_[m]);
      for (int k = std::max(k0, 0); k <= std::min(k1, FRAME / 2); k++) {
        float w = k <= fb_c_[m] ? (k - fb_lo_[m]) / (fb_c_[m] - fb_lo_[m] + 1e-6f)
                                : (fb_hi_[m] - k) / (fb_hi_[m] - fb_c_[m] + 1e-6f);
        if (w > 0) e += w * (double)mag[k] * mag[k];
      }
      logmel[m] = std::log((float)e + 1e-6f);
    }
    for (int k = 0; k < N_CEP; k++) {
      float s = 0.0f;
      for (int m = 0; m < N_MEL; m++) s += dct_[k][m] * logmel[m];
      out[r * N_CEP + k] = s;
    }
  }
  // cepstral mean normalisation: removes the room and the microphone
  for (int k = 0; k < N_CEP; k++) {
    float mean = 0.0f;
    for (int r = 0; r < rows; r++) mean += out[r * N_CEP + k];
    mean /= rows > 0 ? rows : 1;
    for (int r = 0; r < rows; r++) out[r * N_CEP + k] -= mean;
  }
  return rows;
}

// ================================================================== WordBank
void WordBank::quantise(const float* feats, int rows, Template& t) {
  // Long takes are resampled down rather than cut, so the whole word is kept.
  int n = std::min(rows, MAX_FRAMES);
  t.n = (uint8_t)n;
  for (int i = 0; i < n; i++) {
    int src = rows <= MAX_FRAMES ? i : (int)((int64_t)i * rows / MAX_FRAMES);
    for (int k = 0; k < Mfcc::N_CEP; k++) {
      float v = std::round(feats[src * Mfcc::N_CEP + k] * SCALE);
      t.f[i][k] = (int8_t)std::max(-127.0f, std::min(127.0f, v));
    }
  }
}

float WordBank::dtw(const Template& a, const Template& b) {
  const int n = a.n, m = b.n;
  if (n == 0 || m == 0) return 1e9f;
  const int band = std::max(6, (int)(0.3f * std::max(n, m)));
  static float prev[MAX_FRAMES + 1], cur[MAX_FRAMES + 1];
  const float INF = 1e30f;
  for (int j = 0; j <= m; j++) prev[j] = INF;
  prev[0] = 0.0f;
  for (int i = 1; i <= n; i++) {
    cur[0] = INF;
    int centre = (int)((int64_t)i * m / n);
    for (int j = 1; j <= m; j++) {
      if (std::abs(j - centre) > band) { cur[j] = INF; continue; }
      float d = 0.0f;
      for (int k = 0; k < Mfcc::N_CEP; k++) {
        float e = (a.f[i - 1][k] - b.f[j - 1][k]) * (1.0f / SCALE);
        d += e * e;
      }
      d = std::sqrt(d);
      float best = std::min(prev[j - 1], std::min(prev[j], cur[j - 1]));
      cur[j] = d + best;
    }
    std::memcpy(prev, cur, sizeof(float) * (m + 1));
  }
  return prev[m] / (n + m);
}

void WordBank::begin() {
  teaching_ = true;
  pending_.n_tpl = 0;
}

int WordBank::add(const float* feats, int rows) {
  if (!teaching_ || pending_.n_tpl >= PER_WORD) return pending_.n_tpl;
  quantise(feats, rows, pending_.tpl[pending_.n_tpl]);
  return ++pending_.n_tpl;
}

int WordBank::commit() {
  teaching_ = false;
  if (pending_.n_tpl < 2) return -1;
  // The takes have to sound like each other, or it would be learning noise.
  float worst = 0.0f, sum = 0.0f;
  int pairs = 0;
  for (int i = 0; i < pending_.n_tpl; i++)
    for (int j = i + 1; j < pending_.n_tpl; j++) {
      float d = dtw(pending_.tpl[i], pending_.tpl[j]);
      worst = std::max(worst, d);
      sum += d;
      pairs++;
    }
  if (worst > TAKES_DISAGREE) return -1;
  if (n_ >= MAX_WORDS) return -1;
  pending_.spread = std::max(MIN_SPREAD, sum / pairs);
  words_[n_] = pending_;
  return n_++;
}

float WordBank::score(const Template& q, const Word& w) {
  float d[PER_WORD];
  for (int t = 0; t < w.n_tpl; t++) d[t] = dtw(q, w.tpl[t]);
  std::sort(d, d + w.n_tpl);
  float s = w.n_tpl >= 2 ? 0.5f * (d[0] + d[1]) : d[0];
  return s / w.spread;
}

int WordBank::match(const float* feats, int rows, float* cost) const {
  static Template q;
  quantise(feats, rows, q);
  float best = 1e30f, second = 1e30f;
  int bi = -1;
  for (int w = 0; w < n_; w++) {
    float d = score(q, words_[w]);
    if (d < best) { second = best; best = d; bi = w; }
    else if (d < second) second = d;
  }
  if (cost) *cost = best;
  if (bi < 0 || best > ACCEPT) return -1;
  if (second < 1e29f && best / second > MARGIN) return -1;   // too close to call
  return bi;
}

size_t WordBank::serialize(uint8_t* out, size_t cap) const {
  size_t need = 8 + (size_t)n_ * sizeof(Word);
  if (need > cap) return 0;
  std::memcpy(out, "PGW1", 4);
  uint32_t n = (uint32_t)n_;
  std::memcpy(out + 4, &n, 4);
  std::memcpy(out + 8, words_, n_ * sizeof(Word));
  return need;
}

bool WordBank::deserialize(const uint8_t* in, size_t len) {
  if (len < 8 || std::memcmp(in, "PGW1", 4)) return false;
  uint32_t n;
  std::memcpy(&n, in + 4, 4);
  if (n > (uint32_t)MAX_WORDS || len < 8 + n * sizeof(Word)) return false;
  std::memcpy(words_, in + 8, n * sizeof(Word));
  n_ = (int)n;
  return true;
}

}  // namespace pingu
