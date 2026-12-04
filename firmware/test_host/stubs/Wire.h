#pragma once
#include <cstdint>
struct TwoWire { bool begin(int, int); void setClock(uint32_t); void beginTransmission(uint8_t); size_t write(uint8_t); uint8_t endTransmission(bool = true); uint8_t requestFrom(int, int, int); int available(); int read(); };
extern TwoWire Wire;
