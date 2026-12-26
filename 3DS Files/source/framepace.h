// framepace.h -- how a world frame waits for the screen.
//
// C3D_FrameBegin(C3D_FRAME_SYNCDRAW) waits for a vblank that comes after the
// call. A frame that takes 34 ms, just over two vblanks, therefore waits for the
// one after and is on screen for 50 ms.
//
// A paced frame begins with C3D_FrameBegin(0), which waits only for the last
// frame's GPU work, and its C3D_FrameEnd() waits until the last frame's swap has
// been shown (gspIsPresentPending, both screens). That still keeps the display
// transfer from writing the framebuffer that is on screen, and allows at most one
// frame a vblank, but a 34 ms frame is shown at the first vblank after it is done.
//
// Both calls are linker wraps (--wrap in the Makefile), so every C3D_FrameEnd(),
// the loading screens' and movies' included, closes a paced frame the same way. A
// frame begun with C3D_FRAME_SYNCDRAW is left exactly as citro3d does it.
// begun with C3D_FRAME_SYNCDRAW is left exactly as citro3d does it.
#pragma once

#include <3ds.h>

// True paces the world's frames on the present; config DbgFramePace=0 goes back
// to C3D_FrameSync for comparison.
extern bool g_framePace;

// The time this window's frame ends spent waiting for the last swap, read
// and cleared by the profiler.
u64 framepace_wait_ticks_take(void);

// Successful C3D_FrameBegin()s so far: one that moved inside a main-loop frame
// means a loading screen or a scene start drew frames of its own in it.
u32 framepace_begun(void);

// linearFree(p) once the GPU can no longer touch it: at the next successful
// C3D_FrameBegin(). Inside a frame, citro3d's C3D_SyncDisplayTransfer() and
// C3D_SyncTextureCopy() only queue the copy, which runs at C3D_FrameEnd(), so
// memory freed in the same frame could be reused before the copy reads or writes
// it.
void framepace_free_after_gpu(void* p);
