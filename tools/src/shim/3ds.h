// Just enough of libctru for a source module to build on the PC, for the checks.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;
typedef int32_t  Result;

static inline u64   osGetTime(void) { return 0; }
static inline void* linearAlloc(size_t n) { return malloc(n); }
static inline void  linearFree(void* p) { free(p); }
