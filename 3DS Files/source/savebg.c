// The save thread: one waiting snapshot of the profile, written until it succeeds. See
// savebg.h.
#include "savebg.h"

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Heap one save needs: the whole file, and stdio's own buffers. Kept allocated between
// saves and freed just before one, so that a full heap cannot make it fail.
#define SAVE_RESERVE  (PROFILE_FILE_SIZE + 24 * 1024)
#define RETRY_MS      2000     // wait between tries
#define HURRY_TRIES   3        // tries left once savebg_wait() is waiting

static NfsProfile    s_snap;    // the profile to write
static LightLock     s_lock;    // s_snap, and the save being written from it
static LightEvent    s_wake;
static Thread        s_thread;
static void*         s_reserve; // SAVE_RESERVE bytes, see above
static volatile bool s_want;    // s_snap is not on the card yet
static volatile bool s_hurry;   // savebg_wait() is waiting
static void        (*s_log)(const char*);

// One try at writing s_snap, with the reserve given back to the heap for it.
static bool writeOnce(void) {
	free(s_reserve);
	s_reserve = NULL;
	const bool ok = profile_save_career(&s_snap);
	s_reserve = malloc(SAVE_RESERVE);
	return ok;
}

// Sleeps until a save is queued, then tries every RETRY_MS until it is written.
static void saveThread(void* arg) {
	(void)arg;
	for (;;) {
		LightEvent_Wait(&s_wake);
		int tries = 0, hurried = 0;
		while (s_want) {
			char b[96];
			const u64 t0 = svcGetSystemTick();
			LightLock_Lock(&s_lock);
			const bool ok = writeOnce();
			if (ok)
				s_want = false;
			LightLock_Unlock(&s_lock);
			tries++;
			snprintf(b, sizeof(b), "save thread: %s in %lu ms (try %d)",
				ok ? "written" : "FAILED", (unsigned long)
				((svcGetSystemTick() - t0) / (SYSCLOCK_ARM11 / 1000)), tries);
			if (s_log)
				s_log(b);
			if (ok)
				break;
			if (s_hurry && ++hurried >= HURRY_TRIES) {
				s_want = false;
				if (s_log)
					s_log("save thread: gave up -- the career is NOT on the card");
				break;
			}
			for (int ms = 0; ms < RETRY_MS && !s_hurry; ms += 50)
				svcSleepThread(50 * 1000000LL);
			if (s_hurry)
				svcSleepThread(100 * 1000000LL);
		}
	}
}

void savebg_init(void (*log)(const char*)) {
	if (s_thread)
		return;
	s_log = log;
	LightLock_Init(&s_lock);
	LightEvent_Init(&s_wake, RESET_ONESHOT);
	s_reserve = malloc(SAVE_RESERVE);
	// One priority step below the main thread, like the log's writer: both spend
	// their time waiting on the card.
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	prio = prio + 1 > 0x3F ? 0x3F : prio + 1;
	s_thread = threadCreate(saveThread, NULL, 16 * 1024, prio, -1, true);
	if (!s_thread && s_log)
		s_log("save thread: would not start -- saves stay on the main thread");
}

bool savebg_save(NfsProfile* p) {
	if (!p->isLoaded || !p->sourcePath[0])
		return false;
	if (!s_thread)
		return profile_save_career(p);
	// Held only while an earlier save is on its way to the card.
	LightLock_Lock(&s_lock);
	// The "this slot was reset" marks move to the copy: left set in `p` they would
	// also apply to the next save. Those of a queued save that never reached the card
	// are carried over.
	unsigned char career[sizeof(p->careerCarWrite)], tuned[sizeof(p->tunedCarWrite)];
	const bool unwritten = s_want && strcmp(s_snap.sourcePath, p->sourcePath) == 0;
	memcpy(career, s_snap.careerCarWrite, sizeof(career));
	memcpy(tuned, s_snap.tunedCarWrite, sizeof(tuned));
	memcpy(&s_snap, p, sizeof(s_snap));
	for (size_t i = 0; unwritten && i < sizeof(career); i++)
		s_snap.careerCarWrite[i] |= career[i];
	for (size_t i = 0; unwritten && i < sizeof(tuned); i++)
		s_snap.tunedCarWrite[i] |= tuned[i];
	memset(p->careerCarWrite, 0, sizeof(p->careerCarWrite));
	memset(p->tunedCarWrite, 0, sizeof(p->tunedCarWrite));
	s_want = true;
	LightLock_Unlock(&s_lock);
	LightEvent_Signal(&s_wake);
	return true;
}

void savebg_wait(void) {
	if (!s_thread || !s_want)
		return;
	s_hurry = true;
	while (s_want)
		svcSleepThread(5 * 1000000LL);
	s_hurry = false;
}
