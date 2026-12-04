#!/bin/sh
# Every on-robot test that can run on a PC. Needs g++ and python3 with numpy.
set -e
cd "$(dirname "$0")"
LIB=../penguin/lib/pingu
python3 ../intents.py
echo "== learning, words, voice"
g++ -std=c++17 -O2 -Wall -Wextra -I$LIB learn_main.cpp $LIB/*.cpp -o /tmp/pingu_learn && /tmp/pingu_learn
echo "== firmware main.cpp with fake hardware"
g++ -std=gnu++17 -O1 -Wall -Wno-unused-parameter -Wno-unused-function -Istubs -I../penguin/include \
    -I$LIB -I../penguin/src sim_main.cpp $LIB/*.cpp -o /tmp/pingu_sim && /tmp/pingu_sim
echo "== firmware type-check against Arduino-ESP32 / ESP-SR signatures"
for f in ../penguin/src/*.cpp; do
  g++ -std=gnu++17 -fsyntax-only -Wall -Wextra -Wno-unused-parameter -Istubs -I../penguin/include \
      -I$LIB -I../penguin/src "$f"
done
echo "   clean"
echo "== C++ listeners vs the Python reference"
python3 parity.py
