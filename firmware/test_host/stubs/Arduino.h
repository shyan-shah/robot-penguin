// Host stub for type-checking only. Signatures follow arduino-esp32 3.x.
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include "esp_err.h"
uint32_t millis();
void delay(uint32_t);
uint32_t esp_random();
template <class T, class L, class H> auto constrain(T x, L lo, H hi) -> decltype(x + lo + hi) { return x < lo ? lo : x > hi ? hi : x; }
#define PI 3.14159265358979
struct HardwareSerial { void begin(unsigned long); int printf(const char*, ...); size_t println(const char*); size_t print(const char*); };
extern HardwareSerial Serial;
