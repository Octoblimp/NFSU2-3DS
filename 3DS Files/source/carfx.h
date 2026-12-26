// Particle effects fired from a car: the Nitrous Purge spray in the shop, the nitrous
// flame at the exhausts, breaking glass, and the flag girl's flares.
//
// The data is GLOBAL/CARFX.nfsa (tools/carfx_pack.py): an afx.c pack of emitter
// templates with a table of the purge parts appended (which emitter groups each part
// uses, which nozzles it fits, its tinted colour curves).
//
// Retail sources (Speed.elf):
//   UpdateCarParts            0x802334D0  builds the purge's emitters and nozzles
//   TriggerEffect             0x80238A78  bursts every emitter at each position of
//                                         its kind
//   TriggerCarTerrainEffects  0x80221D38  nitrous flame: 1.0 while the bottle burns,
//                                         level / 3.5 on a gear-change backfire
//   Car::TriggerEffect        0x80230FA8  hands the effect the car's matrix/velocity
//   CarRenderInfo ctor        0x802314C0  exhaust list from the exhaust markers
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>
#include "afx.h"
#include "carkit.h"

void carfx_set_log(void (*sink)(const char* msg));

// Opens CARFX.nfsa. False when it is missing or malformed (or packed without the
// purge table); the effects then draw nothing and the purge only sounds.
bool carfx_open(const char* path);
void carfx_close(void);
bool carfx_is_open(void);

// Fits a Nitrous Purge part to the frontend's car. `part` is the car's slot 0xA2 part
// (0 for none), `kit` its assembly (the hood markers), `wheel` the front wheels FL
// then FR as { x, y, z, radius } in car space (NULL when unknown: no wheel nozzles).
// Does nothing if the part is already set. The request outlives carfx_close():
// carfx_open() builds it again.
void carfx_set_purge(u32 part, const CarKitInfo* kit, const float wheel[2][4]);

// Fires one purge burst from every nozzle. `rot` (rows: forward, left, up) and
// `origin` place the car as in carneon_draw(); `eye` is the camera, used for the
// emitters' maximum distance. Retail FETriggerCarEffect(13).
void carfx_trigger_purge(const float rot[3][3], const float origin[3], const float eye[3]);

// Advance and draw all of these particles; see afx.h.
void carfx_update(float dt, const float eye[3]);
void carfx_draw(const C3D_Mtx* vp, const AfxView* view);

// Sets the player's car's exhaust tips from kit->exhaust (none for a NULL kit). Kept
// across carfx_close().
void carfx_set_exhaust(const CarKitInfo* kit);

// Fires the nitrous flame once from every exhaust tip. `rot`/`origin` as in
// carfx_trigger_purge(); `vel` is the car's world velocity, which the flame inherits.
void carfx_trigger_nitro(float intensity, const float rot[3][3], const float origin[3],
	const float vel[3], const float eye[3]);
// One burst of the flag girl's flare (glow, smoke and sparks) at `pos` (world), thrown
// along `dir` (the flare's axis, any length) at 2 m/s.
void carfx_trigger_flare(const float pos[3], const float dir[3], const float eye[3]);
// Call every frame with the player's car's velocity: live flame and glass particles
// are carried along with it (see afx.c).
void carfx_car_velocity(const float vel[3]);
// Exhaust tips known, for the log.
int carfx_exhausts(void);

// Sets where the player's car's glass and lights break, from kit->glassPos (none for a
// NULL kit). Kept across carfx_close(). Returns the number of positions.
int carfx_set_glass(const CarKitInfo* kit);
// Fires a CARFX_BREAK_* effect on the player's car. `effect` is the damaged item's
// CarEffectParameters index (15..29); it bursts at every position of its glass list.
// Mirrors, plates and the centre brake light do nothing, as in retail: the PC data has
// no emitters for them. Other arguments as carfx_trigger_nitro().
void carfx_trigger_break(int effect, float intensity, const float rot[3][3],
	const float origin[3], const float vel[3], const float eye[3]);
// Debug: logs a few flame particles in the car's frame.
void carfx_probe_nitro(const float rot[3][3], const float origin[3]);

// Particles alive, for the log.
int carfx_particles(void);
// The purge's current state, for the log: the fitted part (0 for none or shut), its
// emitters, its nozzles, and the quads drawn by the last carfx_draw() (-2 shut, -1
// nothing drawn).
void carfx_purge_state(u32* part, int* copies, int* nozzles, int* quads);
