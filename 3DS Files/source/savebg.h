// Writes the career save from a background thread.
//
// profile_save_career() reads the save back, rewrites it and checks it, which takes
// 0.1 to 0.3 s of card time. To keep that off the main thread, the profile is copied
// here and the thread does the rest.
#ifndef SAVEBG_H
#define SAVEBG_H

#include <stdbool.h>
#include "profile_save.h"

// Starts the thread. Call once, on the main thread, before the first save.
void savebg_init(void (*log)(const char*));

// Queues `p` as it stands now, and clears its careerCarWrite and tunedCarWrite as
// profile_save_career() does. A save that fails is tried again until it is written or
// a newer one replaces it. False when the profile has no save file. Without the
// thread it saves here and returns whether that worked.
bool savebg_save(NfsProfile* p);

// Blocks until nothing is left to write, giving up after three more failed tries. Call
// it before anything else touches the save files, and before the game closes.
void savebg_wait(void);

#endif
