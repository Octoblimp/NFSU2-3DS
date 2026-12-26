// Splits the app's memory between the two heaps, replacing libctru's own startup
// code (the weak __system_allocateHeaps).
//
// A 3DS process has two heaps:
//   * the linear heap: PHYSICALLY CONTIGUOUS and visible to the GPU. Everything
//     from linearAlloc() lives here: textures, vertex buffers, audio buffers.
//   * the malloc heap: ordinary CPU memory for file loads, decompression output
//     and decode scratch.
//
// Why not libctru's split: by default it caps the linear heap at 32MB and gives
// all the rest to malloc. app.rsf asks for a much larger memory grant (178MB on a
// New 3DS), and that is wanted for textures and geometry.
//
// Why not just set __ctru_heap_size: libctru then asks for everything else as one
// linear block, and panics (svcBreak) before main() if the kernel refuses. The
// kernel does refuse on hardware, because the block must be physically contiguous
// and FCRAM comes in 128MB banks that a block cannot cross. Emulators do not
// enforce this, so a split that works there proves nothing.
//
// So this version:
//   * asks for at most one bank of linear memory, and steps the request down until
//     the kernel accepts it. The largest free run depends on what the kernel has
//     already placed, so it can only be found by trying.
//   * takes the linear heap first, while the region is least fragmented. The
//     malloc heap does not need contiguous pages.
//   * only panics if not even the smallest malloc heap can be had.
//
// Nothing here checks the console model: the resource limit already reflects the
// grant. What was asked for and what came back is kept in g_heapInfo, and
// initPlatformPerf() in main.c logs it.

#include <3ds.h>
#include <3ds/allocator/mappable.h>
#include <malloc.h>
#include <unistd.h>
#include "heapcfg.h"

// libctru's heap globals, which no installed header declares. The rest of libctru
// relies on them, so whatever this file allocates must be recorded here exactly:
// linear.o builds its allocator from the linear pair on the first linearAlloc(),
// and __libctru_exit() frees both blocks by these addresses and sizes.
extern u32 __ctru_heap;
extern u32 __ctru_heap_size;
extern u32 __ctru_linear_heap;
extern u32 __ctru_linear_heap_size;

// newlib sbrk window. initSystem() carves the main thread stack
// (__stacksize__, 32KB) off the front of it immediately after we return, so
// the malloc heap must always stay substantially larger than that.
extern char* fake_heap_start;
extern char* fake_heap_end;

NfsuHeapInfo g_heapInfo;

#define HEAP_WANT   (28u * 1024 * 1024)  // enough for the port's malloc use
#define HEAP_MIN    ( 4u * 1024 * 1024)
#define HEAP_STEP   ( 4u * 1024 * 1024)

// FCRAM is organised in 128MB physical banks and a contiguous block cannot cross
// from one to the next, so this is the ceiling on the linear heap however large the
// memory grant is.
#define FCRAM_BANK  (128u * 1024 * 1024)
#define LINEAR_MIN  ( 4u * 1024 * 1024)
#define LINEAR_STEP ( 4u * 1024 * 1024)  // fine, since every step down is memory lost

#define ALIGN4K(x)  ((u32)(x) & ~0xFFFu)

// Replaces the weak __system_allocateHeaps() in libctru. Called from
// __libctru_init() before main(), after crt0 has already cleared .bss.
void __system_allocateHeaps(void)
{
	s64 commitMax = 0, commitUsed = 0;
	ResourceLimitType kind = RESLIMIT_COMMIT;
	Handle reslimit = 0;
	u32 avail, heapWant, want;
	Result rc;

	// How much this process may commit, minus what loading it already took.
	// The same query stock libctru makes.
	if (R_SUCCEEDED(svcGetResourceLimit(&reslimit, CUR_PROCESS_HANDLE))) {
		svcGetResourceLimitLimitValues(&commitMax, reslimit, &kind, 1);
		svcGetResourceLimitCurrentValues(&commitUsed, reslimit, &kind, 1);
		svcCloseHandle(reslimit);
	}

	if (commitUsed >= 0 && commitMax > commitUsed) {
		avail = ALIGN4K((u32)(commitMax - commitUsed));
	} else {
		// Query failed, so assume the smallest grant any CIA launch path
		// gets (64MB mode, ~1MB already committed). The step-downs below
		// correct it if even that turns out to be optimistic.
		avail = 60u * 1024 * 1024;
		g_heapInfo.queryFailed = 1;
	}

	g_heapInfo.commitMax  = (u32)commitMax;
	g_heapInfo.commitUsed = (u32)commitUsed;
	g_heapInfo.avail      = avail;

	// The malloc heap gets its fixed size, but never more than half of a small
	// grant. (The .3dsx inherits its host process's memory and never sees app.rsf.)
	heapWant = HEAP_WANT;
	if (heapWant > avail / 2)
		heapWant = ALIGN4K(avail / 2);

	// Everything the malloc heap does not want goes to the linear heap, up to one
	// FCRAM bank. Leaving heapWant out here is what guarantees the malloc heap
	// still has budget afterwards. This is an upper bound; the loop below finds
	// what the kernel will actually give.
	want = avail - heapWant;
	if (want > FCRAM_BANK)
		want = FCRAM_BANK;
	want = ALIGN4K(want);
	g_heapInfo.linearAsked = want;

	// Linear heap first, stepping down on refusal.
	for (;;) {
		__ctru_linear_heap = 0;
		g_heapInfo.linearTries++;
		rc = svcControlMemory(&__ctru_linear_heap, 0, 0, want,
		                      MEMOP_ALLOC_LINEAR, MEMPERM_READWRITE);
		if (R_SUCCEEDED(rc)) {
			__ctru_linear_heap_size = want;
			g_heapInfo.linearGot = want;
			break;
		}
		g_heapInfo.linearFailRc = (u32)rc;
		if (want <= LINEAR_MIN) {
			__ctru_linear_heap      = 0;
			__ctru_linear_heap_size = 0;
			break;
		}
		want = (want > LINEAR_MIN + LINEAR_STEP) ? (want - LINEAR_STEP)
		                                         : LINEAR_MIN;
	}

	// Malloc heap second, at the fixed base libctru uses. Its budget was reserved
	// above, so the step-down here should not be needed.
	want = heapWant;
	g_heapInfo.heapAsked = want;
	for (;;) {
		__ctru_heap = 0;
		g_heapInfo.heapTries++;
		rc = svcControlMemory(&__ctru_heap, OS_HEAP_AREA_BEGIN, 0, want,
		                      MEMOP_ALLOC, MEMPERM_READWRITE);
		if (R_SUCCEEDED(rc)) {
			__ctru_heap_size = want;
			g_heapInfo.heapGot = want;
			break;
		}
		g_heapInfo.heapFailRc = (u32)rc;
		if (want <= HEAP_MIN) {
			// Without even this much heap newlib cannot run and there is no way
			// to report anything, so panic as stock libctru would.
			svcBreak(USERBREAK_PANIC);
		}
		want = (want > HEAP_MIN + HEAP_STEP) ? (want - HEAP_STEP) : HEAP_MIN;
	}

	// The rest is what stock __system_allocateHeaps() does on the way out.
	mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);

	fake_heap_start = (char*)__ctru_heap;
	fake_heap_end   = fake_heap_start + __ctru_heap_size;
}

u32 heap_malloc_free(void) {
	const struct mallinfo mi = mallinfo();
	const char* brk = (const char*)sbrk(0);
	const u32 tail = brk && brk != (const char*)-1 && brk < fake_heap_end
		? (u32)(fake_heap_end - brk) : 0;
	return (u32)mi.fordblks + tail;
}

u32 heap_linear_largest(void) {
	u32 lo = 0, hi = linearSpaceFree();
	while (hi - lo > 4096) {
		const u32 mid = lo + (hi - lo) / 2;
		void* p = linearAlloc(mid);
		if (p) {
			linearFree(p);
			lo = mid;
		} else {
			hi = mid;
		}
	}
	return lo;
}
