// Data cache write-back without the GSP round trip. See cacheflush.h.
#include <3ds.h>

#include "cacheflush.h"

// The linker's --wrap names (see the Makefile): __real_ is libctru's own flush,
// and every GSPGPU_FlushDataCache() call in the program lands in __wrap_ below.
Result __real_GSPGPU_FlushDataCache(const void* adr, u32 size);

// After this many refusals the kernel is not asked again.
#define REFUSED_MAX 8

static bool s_gsp;       // debug: always use GSP
static u32  s_refused;   // kernel calls that failed since boot
static u32  s_calls;     // main thread only, since the last cacheflush_take()
static u64  s_ticks, s_worst;

Result __wrap_GSPGPU_FlushDataCache(const void* adr, u32 size)
{
	if (!size)
		return 0;
	const u64 t0 = svcGetSystemTick();
	Result r = -1;
	if (!s_gsp && s_refused < REFUSED_MAX) {
		r = svcStoreProcessDataCache(CUR_PROCESS_HANDLE, (u32)adr, size);
		if (R_FAILED(r))
			s_refused++;
	}
	if (R_FAILED(r))
		r = __real_GSPGPU_FlushDataCache(adr, size);
	// Only the main thread is counted: other threads' flushes are not part of
	// its frame time, and the counters are not locked.
	if (!threadGetCurrent()) {
		const u64 t = svcGetSystemTick() - t0;
		s_calls++;
		s_ticks += t;
		if (t > s_worst)
			s_worst = t;
	}
	return r;
}

Result cacheflush_drop(const void* addr, u32 size)
{
	return __real_GSPGPU_FlushDataCache(addr, size);
}

void cacheflush_use_gsp(bool on)
{
	s_gsp = on;
}

void cacheflush_take(u32* calls, u64* ticks, u64* worst)
{
	if (calls) *calls = s_calls;
	if (ticks) *ticks = s_ticks;
	if (worst) *worst = s_worst;
	s_calls = 0;
	s_ticks = s_worst = 0;
}

u32 cacheflush_refused(void)
{
	return s_refused;
}
