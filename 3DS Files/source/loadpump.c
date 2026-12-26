// Keeps the loading screen moving during a load; see loadpump.h.
#include "loadpump.h"

#include <stdio.h>

#include "linarena.h"

#define TICKS_PER_MS (SYSCLOCK_ARM11 / 1000)

// Reads larger than this are split, with a poll between the pieces: about 20 ms
// of SD time each, less than the gap between pumped frames.
#define LOADPUMP_READ_PIECE (64u << 10)

static void (*s_tick)(void*);   // draws one loading frame; NULL = disarmed
static void* s_ud;
static bool  s_busy;      // inside the tick, which may read files itself
static u64   s_last;      // svcGetSystemTick() of the last frame, 0 for none yet
static int   s_frames;
static u64   s_longest;   // in ticks
static u64   s_drawing;   // in ticks

void loadpump_arm(void (*tick)(void* ud), void* ud) {
	s_tick = tick;
	s_ud = ud;
	s_last = 0;
	s_frames = 0;
	s_longest = 0;
	s_drawing = 0;
}

bool loadpump_armed(void) {
	return s_tick != NULL;
}

void loadpump_mark(u64 frameTicks) {
	const u64 now = svcGetSystemTick();
	if (s_last && now - s_last > s_longest)
		s_longest = now - s_last;
	s_last = now;
	s_frames++;
	s_drawing += frameTicks;
}

void loadpump_poll(void) {
	if (!s_tick || s_busy)
		return;
	// Only the main thread has a NULL Thread in libctru. The audio and section
	// reader threads read files too, and must never draw.
	if (threadGetCurrent() != NULL)
		return;
	if (s_last && svcGetSystemTick() - s_last < (u64)LOADPUMP_MS * TICKS_PER_MS)
		return;
	s_busy = true;
	// The load may be allocating from the world's arena; the frame must not
	// (linarena.h).
	const ArenaSide was = arena_route(ARENA_OFF);
	s_tick(s_ud);
	arena_route(was);
	s_busy = false;
}

void loadpump_take_stats(int* frames, u32* longestMs, u32* drawMs) {
	if (frames)
		*frames = s_frames;
	if (longestMs)
		*longestMs = (u32)(s_longest / TICKS_PER_MS);
	if (drawMs)
		*drawMs = (u32)(s_drawing / TICKS_PER_MS);
	s_frames = 0;
	s_longest = 0;
	s_drawing = 0;
}

// Every fread() in the program comes here (-Wl,--wrap=fread in the Makefile).
// Disarmed it is the real one, timed on the main thread; armed, it polls after
// each read and splits the large ones.
size_t __real_fread(void* buf, size_t size, size_t n, FILE* f);

// Main-thread card use outside a load (loadpump_take_card).
static u32 s_cardOps;
static u64 s_cardTicks;

void loadpump_add_card(u64 ticks) {
	s_cardOps++;
	s_cardTicks += ticks;
}

void loadpump_take_card(u32* ops, u64* ticks) {
	*ops = s_cardOps;
	*ticks = s_cardTicks;
	s_cardOps = 0;
	s_cardTicks = 0;
}

size_t __wrap_fread(void* buf, size_t size, size_t n, FILE* f) {
	if (!s_tick || size == 0) {
		if (threadGetCurrent())
			return __real_fread(buf, size, n, f);
		const u64 t0 = svcGetSystemTick();
		const size_t got = __real_fread(buf, size, n, f);
		loadpump_add_card(svcGetSystemTick() - t0);
		return got;
	}
	// Small enough, or items too big to split.
	if (size * n <= LOADPUMP_READ_PIECE || size > LOADPUMP_READ_PIECE) {
		const size_t got = __real_fread(buf, size, n, f);
		loadpump_poll();
		return got;
	}
	const size_t per = LOADPUMP_READ_PIECE / size;
	size_t done = 0;
	while (done < n) {
		const size_t want = n - done < per ? n - done : per;
		const size_t got = __real_fread((u8*)buf + done * size, size, want, f);
		done += got;
		loadpump_poll();
		if (got < want)
			break;
	}
	return done;
}
