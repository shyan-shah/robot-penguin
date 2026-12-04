// Decodes a PGV1 voice file with the robot's decoder and writes raw int16, so
// parity.py can check it bit for bit against tools/build_voice.py.
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include "voice.h"
int main(int argc, char** argv) {
  if (argc < 3) return 2;
  FILE* f = std::fopen(argv[1], "rb");
  if (!f) return 2;
  std::vector<uint8_t> b;
  uint8_t buf[4096];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
  std::fclose(f);
  if (b.size() < 8 || std::memcmp(b.data(), "PGV1", 4)) return 3;
  uint32_t ns;
  std::memcpy(&ns, b.data() + 4, 4);
  std::vector<int16_t> out(ns + 1);
  pingu::AdpcmDecoder d;
  d.decode(b.data() + 8, (int)((ns + 1) / 2), out.data());
  FILE* o = std::fopen(argv[2], "wb");
  std::fwrite(out.data(), 2, ns, o);
  std::fclose(o);
  return 0;
}
