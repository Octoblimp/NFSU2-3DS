// Car neon: the glowing tubes under the car and in its engine bay and trunk, from the
// GameCube build's CarRenderInfo (Speed.elf):
//
//   UpdateCarParts     0x80233fcc  which markers make the tubes (carkit.c
//                                  collect_neon())
//   UpdateNeonColours  0x80233348  the part's two RGBA colours
//   Render             0x8023ad6c  the per-frame pulse
//   RenderNeon         0x802377f0  which tube sets draw
//   RenderNeon         0x80237af4  one set: distance fade, a capsule per tube
//
// Only the underglow shows in the world. The engine and trunk sets fade with how far
// their panel is open, and only the neon and trunk audio menus and the photo shoot open
// them. Retail also has a cabin set, but never writes its colour, so it never lights;
// it is left out here.
//
// The neon's glow on the ground is a separate effect, drawn by carshadow.c with
// carneon_colour().
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>
#include "carkit.h"

// The camera the tubes face. right/up/fwd are unit world vectors; pxX/pxY are top-screen
// pixels per unit of view-space x/y at depth 1. Shared with carlights.c.
typedef struct {
	float eye[3];
	float right[3];
	float up[3];
	float fwd[3];
	float pxX, pxY;
	u16   fov;        // bAngle units, 65536 to the circle
} CarNeonView;

// One car's neon: the tubes carkit.c found (car space) and the save's NEON, NEON_ENGINE
// and NEON_TRUNK part hashes.
typedef struct {
	CarKitNeonSeg seg[CARKIT_NEON_SEGMENTS];
	int  segs;
	u32  part;
	CarKitNeonSeg engineSeg[CARKIT_ENGINE_NEON];
	int  engineSegs;
	u32  enginePart;
	CarKitNeonSeg trunkSeg[CARKIT_TRUNK_NEON];
	int  trunkSegs;
	u32  trunkPart;
	bool bayLit[2];   // the ENGINE / TRUNK_AUDIO part is level 3, so its neon lights the bay
	double clock;     // world time in seconds, drives the pulse; stops when the world does
} CarNeon;

void carneon_set_log(void (*sink)(const char* msg));

// Loads GLOBAL/NEON.nfsn (tools/neon_pack.py): the colour table and NEONBLUR texture.
// False and a log line when it is missing or malformed; cars then draw without neon.
bool carneon_open(const char* path);
void carneon_close(void);

// Fills in a car's tubes and parts from its assembled kit; clear removes them.
void carneon_setup(CarNeon* n, const CarKitInfo* info);
void carneon_clear(CarNeon* n);
// Advances the pulse by `dt` seconds of world time.
void carneon_tick(CarNeon* n, float dt);

// The underglow's pulsed colour this frame, packed R | G << 8 | B << 16 | A << 24. 0
// without a NEON part or NEON.nfsn. Works without tubes: the glow on the road needs only
// the part.
u32 carneon_colour(const CarNeon* n);

// The light a level-3 bay gets from its neon, for Model3DPartPose neonAdd: out[0] the
// engine bay, out[1] the trunk, as r, g, b scaled by alpha. Zero unless the ENGINE or
// TRUNK_AUDIO part is level 3.
void carneon_bay_light(const CarNeon* n, float out[2][3]);

// Draws a car's neon into the current target, with the `rot`/`origin` its body is drawn
// with. Additive, depth tested but not written, unfogged. `gain` is as for
// carneon_light_env(). `bayT` is how far the hood and trunk are open, 0..1
// (Model3DPartPose animT[0] / [1]), NULL for both shut. Restores blend, depth and TEV to
// how model3d.c leaves them.
void carneon_draw(const CarNeon* n, const C3D_Mtx* vp, const CarNeonView* v,
	const float rot[3][3], const float origin[3], const float gain[3],
	const float bayT[2]);

// Sets the TEV and blend for an additive light quad (neon, light flares): texture times
// vertex colour, the colour doubled but not the alpha as in the PC's shaders, added in
// proportion to alpha. `gain`, per channel and up to 4, brightens the result to match
// fe_post.c's fepost_glow(); NULL for none. carneon_light_env_end() restores the state.
void carneon_light_env(const float gain[3]);
void carneon_light_env_end(void);
