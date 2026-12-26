// The rear-view mirror at the top of the screen, for the Bumper and Hood cameras
// when the Rearview Mirror option is on.
//
// The view behind the car (110 degrees, from 0.5 m above it) is drawn into a
// small texture: the scenery, through world_draw_env, and the other cars with
// their lights. One quad under the HUD then shows it mirrored left to right,
// darkened by the RVM texture and cut to shape by RVM_MASK.
//
// Retail (SPEED2.EXE) renders a 256x256 target (FUN_005caad0) and draws it at
// 3:1 (FUN_005cbf40); PORT: the target here is 256x64 and the blend and the mask
// are one TEV pass. The full trace is in tools/re/wip501/NOTES.md.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "carneon.h"

typedef struct Rvm Rvm;

// Makes the target (VRAM) and the quads (linear memory); NULL, logged, if either
// does not fit. Make it once and keep it: citro3d will not delete a render target
// inside a frame.
Rvm* rvm_create(void (*log)(const char*));
void rvm_destroy(Rvm* r);

// Starts the mirror's view; call it inside the frame, before the top screen's
// drawing. Binds the target and clears it to black, then sets `vp` to the
// view-projection from `eye` looking along `fwd` with `up`, and `view` to the
// same camera for carlights_draw(). The caller draws the scenery and the cars,
// then binds its own target again.
void rvm_begin(Rvm* r, const float eye[3], const float fwd[3], const float up[3],
	C3D_Mtx* vp, CarNeonView* view);

// Draws the mirror on the bound top-screen target: darkened by `frame`'s alpha
// (RVM) and cut to `mask`'s (RVM_MASK). With either NULL it is a plain rectangle.
// Leaves depth testing and blending as the world draws them.
void rvm_draw(Rvm* r, const C3D_Tex* frame, const C3D_Tex* mask);
