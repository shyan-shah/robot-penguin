// Runs the on-robot listeners over a raw float32 16 kHz file and prints what
// they decided, one JSON object per line. parity.py compares this against the
// Python reference on the same audio.
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "beat.h"
#include "listen.h"

using namespace pingu;

int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: %s audio.f32\n", argv[0]); return 2; }
  FILE* f = std::fopen(argv[1], "rb");
  if (!f) return 2;
  std::vector<float> x;
  float buf[4096];
  size_t n;
  while ((n = std::fread(buf, sizeof(float), 4096, f)) > 0) x.insert(x.end(), buf, buf + n);
  std::fclose(f);

  MusicWatcher mw;
  std::vector<float> segbuf(Segmenter::MAX_HOPS * HOP);
  Segmenter seg(segbuf.data());
  std::vector<float> scratch(2 * Segmenter::MAX_HOPS);
  BeakDriver beak;
  double beak_sum = 0;
  int beaks = 0;
  for (size_t i = 0; i + HOP <= x.size(); i += HOP) {
    const float* h = &x[i];
    MusicEvent ev = mw.push(h);
    if (ev == MusicEvent::Start)
      std::printf("{\"music\":\"start\",\"t\":%.3f,\"bpm\":%.2f}\n", i / (double)FS, mw.bt.bpm);
    if (ev == MusicEvent::Stop) std::printf("{\"music\":\"stop\",\"t\":%.3f}\n", i / (double)FS);
    int len = seg.push(h);
    if (len) {
      float ls = laugh_score(seg.seg(), len, scratch.data());
      std::printf("{\"seg\":%.3f,\"t\":%.3f,\"laugh\":%.4f}\n", len / (double)FS, i / (double)FS, ls);
    }
    beak_sum += beak.push(h, HOP);
    beaks++;
  }
  std::printf("{\"beak_mean\":%.4f}\n", beak_sum / beaks);
  return 0;
}
