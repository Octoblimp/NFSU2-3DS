// The wet road's reflection (retail eDisplayFrame's views 4 and 5).
//
// Before the main view the scene is drawn once more into a capture: reflective props
// upside down about their own origins (world_draw_reflection), the player's car mirrored
// about its floor plane (RenderCarReflections), and the cars' flares and road lights
// (CARLIGHTS_REFLECTION). The road's wet batches (retail's sub-mesh flag 0x40) then add
// the capture at their own place on screen, with the road texture's alpha as the wetness
// (model3d_set_reflection, scenerf.v.pica).
//
// This module holds the capture, a 128x256 RGB565 render target in VRAM with its own
// depth, in the top screen's orientation, and a second one for level 3's blur. Create it
// outside a frame and keep it, like the env map.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

typedef struct Reflection Reflection;

// NULL (and a log line) when there is no VRAM or the shader will not load;
// the road is then drawn dry.
Reflection* reflection_create(void (*log)(const char*));
void reflection_destroy(Reflection* r);

// Binds the capture and clears it to black. Draw the reflected scene through the player's
// view-projection, then bind the screen again. Leaves depth testing as the world has it.
void reflection_begin(Reflection* r);

// The capture, for model3d_set_reflection(). NULL for a NULL reflection.
const C3D_Tex* reflection_texture(const Reflection* r);

// Blurs the capture for g_RoadReflectionEnable 3, along the screen's x and then its y, with
// weights 1/3 at +-1 texel and 1/6 at +-3 and none at the centre (SPEED2.EXE FUN_005C7E40).
// Call it after the props and the car's body, before the lights. Leaves the capture bound
// and depth testing as the world has it. False, having drawn nothing, when the blur's
// resources could not be made.
bool reflection_blur(Reflection* r);

// Debug: how the road reads past the capture's edge. Off (the default) is a black border,
// on repeats the edge texel as the GameCube does.
void reflection_set_edge_clamp(Reflection* r, bool edge);

// Debug: reads the capture back. Waits for the GPU, then writes its mean, brightest, lit
// share and corner texels into `stats` and, with `bmpPath`, a 256x128 BMP the way round the
// screenshots are. False without a capture or the linear memory for the copy.
bool reflection_probe(const Reflection* r, const char* bmpPath, char* stats, int statsSize);

// `vp` times the mirror about the car's own z = 0 plane (the road under its wheels). Draw
// the reflected car through it with model3d_draw_car_xform() and the car's normal
// `rot`/`origin`, which keeps its lighting right.
void reflection_car_vp(C3D_Mtx* out, const C3D_Mtx* vp, const float rot[3][3],
	const float origin[3]);
