#ifndef NFSU2_LOADPUMP_H
#define NFSU2_LOADPUMP_H

#include <3ds.h>

// Keeps the loading screen moving while a load blocks the main thread.
//
// Retail loads on a separate thread and draws Loading.fng over it. Here world
// entry, world leave and a race's track switch run straight through on the main
// thread, so their frames are "pumped" from inside the load: every fread() (the
// link wraps it, see the Makefile) and the long loops call loadpump_poll(), which
// draws a frame once LOADPUMP_MS has passed since the last. Large reads are split
// so that one bank cannot hold the screen still.
//
// Main thread only, and never from inside a frame: the tick sees
// C3D_FrameBegin() refuse and draws nothing.

#define LOADPUMP_MS 33   // time between pumped frames

// Arms the pump with the loading screen's tick, or disarms it on NULL.
void loadpump_arm(void (*tick)(void* ud), void* ud);
bool loadpump_armed(void);

// Draws a frame if one is due. Cheap when it is not, and a no-op off the main
// thread or with the pump disarmed.
void loadpump_poll(void);

// The tick calls this after each frame it draws, with the ticks that frame took,
// so the pump can space its own frames from the load's.
void loadpump_mark(u64 frameTicks);

// Debug: how many card reads and opens the main thread made outside a load since
// the last call, and the ticks they took.
void loadpump_take_card(u32* ops, u64* ticks);
// Counts one more; modfs.c's fopen wrap adds its opens here.
void loadpump_add_card(u64 ticks);

// Frames drawn, the longest gap between two and the time spent drawing since the
// last call, for the load log. Any pointer may be NULL.
void loadpump_take_stats(int* frames, u32* longestMs, u32* drawMs);

#endif
