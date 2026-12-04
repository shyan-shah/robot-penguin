#pragma once
#include <cstddef>
#include <cstdint>
#define MALLOC_CAP_SPIRAM (1 << 10)
#define MALLOC_CAP_INTERNAL (1 << 11)
#define MALLOC_CAP_8BIT (1 << 2)
void* heap_caps_malloc(size_t, uint32_t);
void* heap_caps_calloc(size_t, size_t, uint32_t);
