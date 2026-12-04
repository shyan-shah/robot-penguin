#pragma once
#include <cstdint>
#include <cstddef>
struct File { size_t read(uint8_t*, size_t); size_t write(const uint8_t*, size_t); void close(); explicit operator bool() const; };
struct LittleFSFS { bool begin(bool formatOnFail = false); File open(const char*, const char* mode = "r"); };
extern LittleFSFS LittleFS;
