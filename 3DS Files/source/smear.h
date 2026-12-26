// The speed smear (motion blur) over the finished 3D frame, stronger under nitrous. It is
// the world screen effect behind the Motion Blur option (Speed.elf eMotionBlurEffect,
// 0x801DC9B4).
//
// Call smear_update() once a frame, then smear_draw() for each eye over the finished 3D and
// before the 2D. The frame copy it takes is shared with other screen effects (rain.c,
// trails.c, bleach.c).
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

void smear_set_log(void (*sink)(const char* msg));

// Tells the smear about this frame's camera: its eye and unit axes in world space, `dt`
// seconds after the last. `nos` is whether the nitrous look is on (bottle burning, not a
// blow-off, car moving). Call once a frame before any smear_draw(). `on` false (option
// off, or a cut) forgets the camera and drops the nitrous ramp.
void smear_update(bool on, float dt, const float eye[3], const float right[3],
	const float up[3], const float fwd[3], bool nos);

// Copies `target` (an eye's RGBA8 buffer, bound, with its 3D finished) and draws the smears
// over it. False when nothing was drawn (too slow, off, or no buffer). Leaves `target`
// bound and the world's depth test and blend set.
bool smear_draw(C3D_RenderTarget* target);

// The eye's frame as a texture, for the rain's lens drops: the copy smear_draw() took, or
// a new one when `copied` is false (smear_draw() drew nothing this eye). RGBA8, the
// frame's 240 columns and its rows at the top. `target` stays bound. NULL without a
// buffer.
const C3D_Tex* smear_capture(C3D_RenderTarget* target, bool copied);

// The capture's texture without copying anything into it. NULL without a buffer.
const C3D_Tex* smear_texture(void);

// For the log: the last frame's speed factor (0..1), the nitrous ramp (0..15) and its
// state (0 off, 1 rising, 2 falling, 3 full).
void smear_debug(float* speedK, float* nosT, int* nosState);

// Gives the capture 512 KB of VRAM of its own while the world is open, since fe_post's scene
// buffer is released then. Call with `on` at world entry, before the textures load, and
// with false at exit. Without VRAM to spare the capture uses linear memory.
void smear_world_buffer(bool on);
