// The env map the cars reflect in the world: the street on the paint and chrome.
//
// As on the GameCube, up to six 64x64 faces of the surroundings are rendered from 0.95 m
// over the player's car (UpdateEnvironmentMapCameras) and folded into a 128x128 sphere map
// (cSphereMap::genSphereMap). Every car's reflective batches then add that map's texel at
// their normal (model3d.c, drawEnv). world.c's world_draw_env() draws a face's scenery.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "world.h"

typedef struct EnvMap EnvMap;

// Makes the face render targets and the sphere map in VRAM. NULL, with a log line, without
// the memory or the shader. Create and destroy it outside a frame only: citro3d cannot
// delete a render target inside one. main.c makes one and keeps it.
EnvMap* envmap_create(void (*log)(const char*));
void envmap_destroy(EnvMap* e);

// Forgets the faces, for a world just entered: the next capture draws all six.
void envmap_reset(EnvMap* e);

// Picks which faces are redrawn each frame:
//   0  faces 0 and 4 every frame and one of 1, 2, 3, 5 in turn (retail)
//   1  one face a frame, round the six
//   2  all six every frame
//   3  PORT: two faces a frame, round three; used on the 3DS instead of 0
// SPEED2.EXE's g_CarEnvironmentMapEnable 1, 2, 3 are modes 1, 0, 2.
void envmap_set_schedule(EnvMap* e, int mode);
// Sets a callback run after each face and after the fold, so the GPU can start on them
// while the CPU records the rest (world_gpu_kick_clean()). NULL, the default, for none.
void envmap_set_kick(void (*kick)(void));
// Debug (DbgEnvFaceOff): faces in `mask` (bit k = face k) are cleared to black once and
// never drawn, to weigh each face's cost against its look.
void envmap_set_face_skip(EnvMap* e, unsigned mask);

// One frame's capture, inside the frame and before the top screen's world. Draws the faces
// due from `envEye` (the car's position + 0.95 m up), oriented by a camera at `camEye`
// looking at it, then the sphere map, and hands it to model3d.c (model3d_set_car_env).
// Leaves one of its own targets bound: the caller must bind the screen again.
void envmap_render(EnvMap* e, const World* w, const float camEye[3],
	const float envEye[3], float ambient, float gain, float invGamma);

// The same capture with something other than the world in the faces, such as the frontend's
// room. `draw` draws one face's scenery through `vp` from `eye` looking along `fwd`, and
// returns the triangles it submitted. `turned` draws each face half a turn about the env
// camera's right axis, which is how SPEED2.EXE's frontend car sees its reflection.
typedef u32 (*EnvMapDraw)(void* ctx, const C3D_Mtx* vp, const float eye[3],
	const float fwd[3]);
void envmap_render_with(EnvMap* e, EnvMapDraw draw, void* ctx, const float camEye[3],
	const float envEye[3], bool turned);

// Debug view (DbgEnvMap=2): the six faces and the sphere map, drawn with citro2d in
// whatever 2D scene is open.
void envmap_draw_debug(const EnvMap* e);

// Triangles and faces the last capture drew.
void envmap_stats(const EnvMap* e, u32* outTris, int* outFaces);
