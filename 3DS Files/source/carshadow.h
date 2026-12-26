// A car's shadow on the road and the pool of neon light under it, from the GameCube
// build's CarRenderInfo::Render (Speed.elf 0x80239018).
//
// A 4x4 grid of vertices under the car's render box is dropped onto the road, and the
// three strips between its rows are drawn with <CAR>_SHADOWIG. With neon they are drawn
// again with <CAR>_NEON in the underglow's colour. Retail's steps:
//
//   0x80239c74  the ground point under the car, and its normal
//   0x80239ce0  the height factor: how far the car is off the road
//   0x8023a710  the grid's box, scaled up as the car rises
//   0x8023a960  each wheel's elevation and slope, for vertices off the road
//   0x8023aa78  each vertex's elevation, and which strips to drop
//   0x8023ac54  the shadow's alpha
//   0x8023b0c0  the glow's colour (+0x354)
//   0x8023b42c  the strips
//
// The textures come from CARS/<CAR>.nfss (tools/carshadow_pack.py). Traffic cars have
// none and draw no grid, as in retail.
//
// The world also gets a second, softer shadow before the grid, the car's collision hull
// cast along the light: carshadow_draw_hull().
// road, on SHADOWRAMP (0x80239de4 .. 0x8023a710): carshadow_draw_hull().
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>
#include <tex3ds.h>
#include "carsim.h"

enum {
	CARSHADOW_TEX_IG = 0,   // <CAR>_SHADOWIG, the world's shadow
	CARSHADOW_TEX_FE,       // <CAR>_SHADOWFE, the frontend's
	CARSHADOW_TEX_NEON,     // <CAR>_NEON, the glow
	CARSHADOW_TEX_COUNT
};

// One car's shadow textures and size.
typedef struct {
	C3D_Tex tex[CARSHADOW_TEX_COUNT];
	bool    have[CARSHADOW_TEX_COUNT];
	bool    additive[CARSHADOW_TEX_COUNT];   // alphaBlendType 2
	float   boxMin[3], boxMax[3];   // the render box, in car space
	bool    ready;                  // textures loaded and box set
} CarShadow;

void carshadow_set_log(void (*sink)(const char* msg));

// Reads CARS/<CAR>.nfss into `s`. False when it is missing or malformed; `s` is then
// empty and draws nothing, so the caller can keep its simple blob shadow.
bool carshadow_load(CarShadow* s, const char* path);
void carshadow_free(CarShadow* s);

// The car's render box, in the frame the body is drawn in: carkit.c's
// shadowMin/Max for an assembled car.
void carshadow_set_box(CarShadow* s, const float boxMin[3], const float boxMax[3]);

// Draws the shadow in the world, then the glow if `neon` (from carneon_colour()) has any
// alpha. `sim` places the car and its wheels, `w`'s ground probe finds the road. Depth
// tested, not written. Restores the state model3d.c expects.
void carshadow_draw(const CarShadow* s, const C3D_Mtx* vp, const CarSimWorld* w,
	const CarSim* sim, u32 neon);

// Draws the hull shadow: the car's collision body cast along the light, its convex hull
// dropped onto the road, corners rounded, fading out along the SHADOWRAMP texture
// (Render, 0x80239de4; SPEED2.EXE 0x62193B). Draw it before carshadow_draw().
// `ramp` / `sub` are SHADOWRAMP from GLOBALB.BUN. `lod` is the car's level of detail,
// 0..2 (none is drawn beyond), and `lodFade` fades the shadow at 2
// (world_car_lod_c_fade()). Which cars and views get one is up to the caller: retail
// only does it at g_CarShadowEnable 2, for world cars in the main view.
void carshadow_draw_hull(const C3D_Tex* ramp, const Tex3DS_SubTexture* sub,
	const C3D_Mtx* vp, const CarSimWorld* w, const CarSim* sim, int lod, float lodFade);

// Draws the shadow in the frontend, where the car stands on a turntable: one flat plane
// at constant alpha, with <CAR>_SHADOWFE. `pos` is where the wheels touch and `yaw` the
// car's angle about +Z, both as for model3d_draw_car(). `neon` as for carshadow_draw().
void carshadow_draw_fe(const CarShadow* s, const C3D_Mtx* vp, const float pos[3],
	float yaw, u32 neon);

// Draws the frontend's tire masks: a black disc in each rim's plane, behind the spokes and
// brake, so a wheel seen from its inner side shows no daylight through it (RenderTireMask,
// Speed.elf 0x80236918, SPEED2.EXE 0x620600). Draw it after the body.
// `tex` / `sub` are TIREMASK from FrontB.lzc; `rim`, `rims` and `inches` are CarKitInfo's
// rim, rims and rimInches; `rot`/`origin` place the car as in carneon_draw(); `fwd` is the
// camera's direction. Alpha tested, depth written.
// PORT: a NULL `fwd` draws every rim's disc, for the DbgNoTireMask=3 debug option.
void carshadow_draw_tiremask(const C3D_Tex* tex, const Tex3DS_SubTexture* sub,
	const C3D_Mtx* vp, const float (*rim)[16], int rims, float inches,
	const float rot[3][3], const float origin[3], const float fwd[3]);

// Draws `n` textured quads for the ground shadows of people in cutscenes (made by
// crowd_shadow_quads()); `tex` is CHARACTERSHADOW. Corners map to UVs (0,0) (1,0) (1,1)
// (0,1). Alpha blended, no depth write.
void carshadow_draw_quads(const C3D_Tex* tex, const Tex3DS_SubTexture* sub,
	const C3D_Mtx* vp, const float (*quad)[4][3], int n);
