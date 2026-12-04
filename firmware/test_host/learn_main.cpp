// Does the on-robot learning actually learn? Host test, synthetic but measured.
//
//   g++ -std=c++17 -O2 -I../penguin/lib/pingu learn_main.cpp ../penguin/lib/pingu/*.cpp
//
// 1. Behaviour learning: a simulated household with hidden tastes. For each
//    command one response gets laughs most of the time; the rest rarely do.
//    Measures how often the penguin picks the favourite after a few weeks, and
//    how fast it follows when the household's taste changes.
// 2. Word teaching: synthetic "words" (vowel and fricative sequences through a
//    source-filter model, every take a bit faster or slower, higher or lower,
//    noisier). Teaches some with three takes each, then measures recognition of
//    new takes and false accepts on words it was never taught.
// 3. Reaction scoring, ADPCM round trip, squawk rendering, and persistence.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "learn.h"
#include "voice.h"

using namespace pingu;

static int fails = 0;
static void check(const char* name, bool ok, const char* detail = "") {
  std::printf("  %s %s %s\n", ok ? "ok  " : "FAIL", name, detail);
  if (!ok) fails++;
}

// ------------------------------------------------------------ household sim
struct HouseResult { float chance, wk1, wk5, after1, after3; bool persist, refuse; size_t bytes; };

static HouseResult household(uint32_t seed) {
  const int N_CTX = 20;
  uint8_t n_opts[N_CTX];
  Rng world(seed), robot(seed * 31 + 11);
  int fav[N_CTX];
  for (int c = 0; c < N_CTX; c++) { n_opts[c] = 3 + c % 4; fav[c] = world.next() % n_opts[c]; }
  static Learner L;
  L.configure(N_CTX, n_opts, 0xABCD);
  ReactionWindow W;

  // The household: favourite gets a laugh 65% of the time, others 12%; any
  // response gets a pat 10% of the time; 25% of the time they carry on talking.
  // A response they dislike gets asked for again 15% of the time.
  auto react = [&](int c, int o, bool* laugh, bool* pat, bool* repeat) {
    float pl = (o == fav[c]) ? 0.65f : 0.12f;
    *laugh = world.uniform() < pl;
    *pat = world.uniform() < 0.10f;
    *repeat = o != fav[c] && world.uniform() < 0.15f;
  };
  float t = 0.0f;
  auto run_days = [&](int days, int* fav_hits, int* total) {
    *fav_hits = *total = 0;
    for (int d = 0; d < days; d++) {
      for (int k = 0; k < 15; k++) {                    // ~15 commands a day
        int c = world.next() % N_CTX;
        Reward r = W.next(c, t);
        if (r.valid) L.reward(r.ctx, r.opt, r.amount);
        int o = L.choose(c, robot);
        (*total)++;
        *fav_hits += o == fav[c];
        bool laugh, pat, repeat;
        react(c, o, &laugh, &pat, &repeat);
        t += 2.0f;                                     // reply plays
        W.open(c, o, t);
        if (laugh) W.laughter();
        if (pat) W.touched();
        if (repeat) { t += 3.0f; Reward rr = W.next(c, t); if (rr.valid) L.reward(rr.ctx, rr.opt, rr.amount);
                      int o2 = L.choose(c, robot); t += 2.0f; W.open(c, o2, t); }
        t += 30.0f + 600.0f * world.uniform();          // gap to the next command
        Reward rt = W.tick(t);
        if (rt.valid) L.reward(rt.ctx, rt.opt, rt.amount);
      }
    }
  };
  HouseResult res{};
  for (int c = 0; c < N_CTX; c++) res.chance += 1.0f / n_opts[c];
  res.chance /= N_CTX;
  int h, n;
  run_days(7, &h, &n);
  res.wk1 = (float)h / n;
  run_days(21, &h, &n);
  run_days(7, &h, &n);
  res.wk5 = (float)h / n;
  // tastes change: a new favourite for every command
  for (int c = 0; c < N_CTX; c++) fav[c] = (fav[c] + 1) % n_opts[c];
  run_days(7, &h, &n);
  res.after1 = (float)h / n;
  run_days(14, &h, &n);
  res.after3 = (float)h / n;

  std::vector<uint8_t> blob(Learner::MAX_BYTES);
  res.bytes = L.serialize(blob.data(), blob.size());
  static Learner L2;
  L2.configure(N_CTX, n_opts, 0xABCD);
  res.persist = L2.deserialize(blob.data(), res.bytes);
  for (int c = 0; c < N_CTX && res.persist; c++) res.persist = L2.best(c) == L.best(c);
  static Learner L3;
  L3.configure(N_CTX, n_opts, 0x1234);
  res.refuse = !L3.deserialize(blob.data(), res.bytes);
  return res;
}

static void behaviour_learning() {
  std::printf("\nbehaviour learning (simulated household, averaged over 5 households)\n");
  HouseResult a{};
  bool persist = true, refuse = true;
  const int K = 5;
  for (int k = 0; k < K; k++) {
    HouseResult r = household(7 + 13 * k);
    a.chance += r.chance / K; a.wk1 += r.wk1 / K; a.wk5 += r.wk5 / K;
    a.after1 += r.after1 / K; a.after3 += r.after3 / K; a.bytes = r.bytes;
    persist &= r.persist; refuse &= r.refuse;
  }
  char buf[160];
  std::snprintf(buf, sizeof buf, "(chance %.0f%%, week 1 %.0f%%, week 5 %.0f%%)", 100 * a.chance, 100 * a.wk1, 100 * a.wk5);
  check("learns each command's favourite response", a.wk5 > 0.6f && a.wk5 > a.chance + 0.3f, buf);
  check("keeps trying the others now and then", a.wk5 < 0.97f, buf);
  std::snprintf(buf, sizeof buf, "(new favourite: week 1 %.0f%%, week 3 %.0f%%)", 100 * a.after1, 100 * a.after3);
  // With ~5 tries per command per week this is data-limited, not algorithm-
  // limited: the test asks that it recovers, and reports how far.
  check("follows when the household's taste changes", a.after3 > a.after1 + 0.1f && a.after3 > a.chance + 0.05f, buf);
  std::snprintf(buf, sizeof buf, "(%zu bytes)", a.bytes);
  check("what it learned survives a power cycle", persist, buf);
  check("a blob from a different vocabulary is refused", refuse);
}

// ---------------------------------------------------------- reaction window
static void reactions() {
  std::printf("\nreaction scoring\n");
  ReactionWindow W;
  W.open(3, 1, 0.0f); W.laughter(); W.touched();
  Reward r = W.tick(9.0f);
  check("laugh + pat = +1.0, scored when the window expires", r.valid && std::fabs(r.amount - 1.0f) < 1e-6f);
  W.open(3, 1, 0.0f);
  r = W.next(3, 4.0f);
  check("same command again within 10 s = -0.6", r.valid && r.repeated && std::fabs(r.amount + 0.6f) < 1e-6f);
  W.open(3, 1, 0.0f);
  r = W.next(5, 4.0f);
  check("a different command within 6 s = +0.3", r.valid && r.kept_talking && std::fabs(r.amount - 0.3f) < 1e-6f);
  W.open(3, 1, 0.0f);
  r = W.tick(9.0f);
  check("silence scores a neutral 0", r.valid && r.amount == 0.0f);
}

// ------------------------------------------------------------ word teaching
struct Phone { float f1, f2, f3; bool fric; float dur; };
static const Phone PHONES[] = {
  {270, 2290, 3010, false, .11f}, {530, 1840, 2480, false, .11f}, {730, 1090, 2440, false, .12f},
  {570, 840, 2410, false, .12f},  {300, 870, 2240, false, .11f},  {660, 1720, 2410, false, .12f},
  {490, 1350, 1690, false, .11f}, {0, 5500, 0, true, .09f},       {0, 3200, 0, true, .09f},
  {440, 1020, 2240, false, .11f},
};
static const int N_PHONES = sizeof(PHONES) / sizeof(PHONES[0]);

static std::vector<float> say(const std::vector<int>& word, Rng& r) {
  float speed = 0.85f + 0.3f * r.uniform(), f0 = 100.0f + 60.0f * r.uniform();
  float fscale = 0.95f + 0.1f * r.uniform(), noise = 0.002f + 0.006f * r.uniform();
  std::vector<float> x(int(0.15f * FS), 0.0f);         // leading silence
  float ph = 0, st[3][2] = {{0}};
  for (int p : word) {
    const Phone& P = PHONES[p];
    int n = int(P.dur * FS / speed * 1.6f);
    for (int i = 0; i < n; i++) {
      float u = (float)i / n, env = std::sin(PI_F * std::min(1.0f, u * 1.3f + 0.0f) ) * 0.8f + 0.2f;
      float src;
      if (P.fric) src = 0.6f * r.normal();
      else { ph += f0 * (1.0f + 0.05f * u) / FS; if (ph > 1) ph -= 1; src = (ph < 0.1f ? 1.0f : -0.1f); }
      float y = 0;
      const float fs3[3] = {P.f1, P.f2, P.f3};
      for (int k = 0; k < 3; k++) {
        if (fs3[k] <= 0) continue;
        float fc = fs3[k] * fscale, rr = std::exp(-PI_F * (80.0f + 40.0f * k) / FS);
        float c = 2 * rr * std::cos(2 * PI_F * fc / FS);
        float v = (1 - rr) * src + c * st[k][0] - rr * rr * st[k][1];
        st[k][1] = st[k][0]; st[k][0] = v;
        y += v * (k == 0 ? 1.0f : 0.6f);
      }
      x.push_back(0.25f * env * y + noise * r.normal());
    }
  }
  for (int i = 0; i < int(0.15f * FS); i++) x.push_back(noise * r.normal());
  return x;
}

static void word_teaching() {
  std::printf("\nword teaching (synthetic words)\n");
  Rng r(42);
  Mfcc mfcc;
  static WordBank bank;
  std::vector<float> feats(WordBank::MAX_FRAMES * 3 * Mfcc::N_CEP);
  auto feat = [&](const std::vector<float>& x) {
    return mfcc.compute(x.data(), (int)x.size(), feats.data(), WordBank::MAX_FRAMES * 3);
  };
  // words: 3-4 phones each, all different sequences
  std::vector<std::vector<int>> words;
  while (words.size() < 14) {
    std::vector<int> w;
    int len = 3 + r.next() % 2;
    for (int i = 0; i < len; i++) w.push_back(r.next() % N_PHONES);
    bool dup = false;
    for (auto& o : words) dup |= o == w;
    if (!dup) words.push_back(w);
  }
  const int TAUGHT = 8;
  int taught_ok = 0;
  for (int w = 0; w < TAUGHT; w++) {
    bank.begin();
    for (int k = 0; k < 3; k++) { auto x = say(words[w], r); int rows = feat(x); bank.add(feats.data(), rows); }
    taught_ok += bank.commit() == w;
  }
  char buf[160];
  std::snprintf(buf, sizeof buf, "(%d of %d)", taught_ok, TAUGHT);
  check("three takes are accepted as one word", taught_ok == TAUGHT, buf);

  int right = 0, wrong = 0, missed = 0, trials = 0;
  for (int w = 0; w < TAUGHT; w++)
    for (int k = 0; k < 15; k++) {
      auto x = say(words[w], r);
      int got = bank.match(feats.data(), feat(x));
      trials++;
      if (got == w) right++; else if (got < 0) missed++; else wrong++;
    }
  int fa = 0, others = 0;
  for (size_t w = TAUGHT; w < words.size(); w++)
    for (int k = 0; k < 10; k++) {
      auto x = say(words[w], r);
      others++;
      fa += bank.match(feats.data(), feat(x)) >= 0;
    }
  std::snprintf(buf, sizeof buf, "(%d/%d right, %d wrong word, %d missed; untaught words accepted %d/%d)",
                right, trials, wrong, missed, fa, others);
  check("recognises taught words in new takes", right >= 0.75f * trials && wrong <= 0.03f * trials, buf);
  check("rarely mistakes an untaught word for a taught one", fa <= 0.1f * others, buf);

  std::vector<uint8_t> blob(WordBank::MAX_BYTES);
  size_t len = bank.serialize(blob.data(), blob.size());
  static WordBank b2;
  bool ok = b2.deserialize(blob.data(), len) && b2.n_words() == TAUGHT;
  auto x = say(words[2], r);
  ok = ok && b2.match(feats.data(), feat(x)) == bank.match(feats.data(), feat(x));
  std::snprintf(buf, sizeof buf, "(%zu bytes for %d words)", len, TAUGHT);
  check("taught words survive a power cycle", ok, buf);
}

// ------------------------------------------------------------------- voice
static void voice() {
  std::printf("\nvoice\n");
  std::vector<int16_t> pcm(16000), back(16000);
  for (int i = 0; i < 16000; i++)
    pcm[i] = (int16_t)(9000 * std::sin(2 * PI_F * 220 * i / 16000.0f) + 3000 * std::sin(2 * PI_F * 1250 * i / 16000.0f));
  std::vector<uint8_t> enc(8000);
  AdpcmDecoder e, d;
  e.encode(pcm.data(), 16000, enc.data());
  d.decode(enc.data(), 8000, back.data());
  double sig = 0, err = 0;
  for (int i = 0; i < 16000; i++) { sig += (double)pcm[i] * pcm[i]; err += (double)(pcm[i] - back[i]) * (pcm[i] - back[i]); }
  float snr = 10 * std::log10(sig / (err + 1));
  char buf[96];
  std::snprintf(buf, sizeof buf, "(SNR %.1f dB, 8000 bytes per second)", snr);
  check("ADPCM round trip is clean", snr > 20.0f, buf);

  Rng r(3);
  Squawker s;
  bool all = true;
  int total_ms = 0;
  for (int m = 0; m < (int)Mood::COUNT; m++)
    for (int v = 0; v < Squawker::VARIANTS; v++) {
      s.start((Mood)m, v, r);
      int16_t out[256];
      int n, tot = 0, peak = 0;
      while ((n = s.render(out, 256)) > 0) { tot += n; for (int i = 0; i < n; i++) peak = std::max(peak, std::abs((int)out[i])); }
      all &= tot > 1600 && tot < 3 * FS && peak > 2000 && peak < 32767;
      total_ms += tot * 1000 / FS;
    }
  std::snprintf(buf, sizeof buf, "(%d calls, %.1f s of audio, none clipped)", (int)Mood::COUNT * Squawker::VARIANTS, total_ms / 1000.0f);
  check("every mood and variant makes an audible, unclipped call", all, buf);
}

int main() {
  behaviour_learning();
  reactions();
  word_teaching();
  voice();
  std::printf("\n%s (%d failed)\n", fails ? "FAILED" : "all passed", fails);
  return fails ? 1 : 0;
}
