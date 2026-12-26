// cacheflush.h -- writes the data cache back without going through GSP.
//
// GSPGPU_FlushDataCache() is a message to the GSP module on the system core,
// answered when that core gets round to it: normally ~0.1 ms, now and then a
// good part of a frame, and a streamed section makes one per texture. The
// kernel does the same job in the calling thread (svcStoreProcessDataCache).
// The Makefile wraps the call at link time, so citro3d's and citro2d's own
// flushes (C3D_TexFlush) take the short way too.
//
// The store only cleans: it writes dirty lines back and drops nothing. A range
// the GPU or a DMA is about to write and the CPU reads afterwards needs the
// lines gone as well, and calls cacheflush_drop().
#pragma once
#include <3ds.h>

// GSP's clean and invalidate: writes dirty lines back and drops them.
Result cacheflush_drop(const void* addr, u32 size);

// Debug (DbgGspFlush=1): sends every flush through GSP again, for comparison.
void cacheflush_use_gsp(bool on);

// The main thread's flushes since the last call: how many, their ticks, the
// longest one. Any of the pointers may be NULL.
void cacheflush_take(u32* calls, u64* ticks, u64* worst);

// Flushes the kernel refused since boot (each fell back to GSP).
u32 cacheflush_refused(void);
