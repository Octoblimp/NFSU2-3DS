// The career save, written from a thread of its own (TASKS.md #565, #567).
//
// profile_save_career() reads the save back, rewrites it and checks it: about
// 0.1 s of card time a save (0.3 s at the worst), which the main thread spent
// standing still. Here the profile is copied and the thread does the rest.
#ifndef SAVEBG_H
#define SAVEBG_H

#include <stdbool.h>
#include "profile_save.h"

// Starts the thread. Call once, on the main thread, before the first save.
void savebg_init(void (*log)(const char*));

// Hands over `p` as it stands now, and clears its careerCarWrite and
// tunedCarWrite as profile_save_career() does. A save that fails is tried again until it
// is written or a newer one replaces it. Without the thread it saves here and
// returns whether that worked.
bool savebg_save(NfsProfile* p);

// Returns when nothing is left to write (three more tries at most). Before
// anything else touches the save files, and before the game closes.
void savebg_wait(void);

#endif
