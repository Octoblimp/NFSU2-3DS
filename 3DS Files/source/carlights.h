// Vehicle and world light flares, the headlights' light on the road, and the player's
// projected headlight beam.
//
// Lamps are not lights in the model. Each HEADLIGHT and BRAKELIGHT part carries markers
// (carkit.c collects them into CarKitLight), and each is drawn as a camera-facing glow
// that grows and brightens as the lamp turns toward the camera and fades out at 200 m. A
// headlight has two layers in the colour of the car's HEADLIGHT_BULB part; a brake light
// has one, a fixed red that is dim at rest (Speed.elf RenderFlaresOnCar 0x80237158,
// eRenderLightFlare 0x800cbfcc).
//
// Headlights also light the road ahead (roadLight() in carlights.c), and the player's
// throw a beam onto the world (carlights_headlight(), drawn by model3d.c). The road's
// reflection draws flares and road light again. Street lamps and props use the same flare
// (carlights_world_draw()).
//
// Textures and bulb colours come from GLOBAL/CARLIGHTS.nfsl (tools/carlights_pack.py);
// without it nothing is drawn.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "carkit.h"
#include "carneon.h"
#include "lightdb.h"
#include "model3d.h"

// One car's lamps, in car space, and its headlight colour.
typedef struct {
	CarKitLight light[CARKIT_LIGHTS];
	int lights;
	u8 bulb[3];          // headlight colour for the flares, halved (0x80 is full)
	u8 beam[3];          // the same at full strength, for the road light and the beam
	bool centreBrakeOff;
	bool set;            // set up from a kit; a cleared one draws nothing
} CarLights;

// How far ahead of the car's origin its foremost headlamp sits, in metres (0 for none).
// For the logs.
float carlights_head_x(const CarLights* l);

// Per-frame flags for carlights_draw() and friends.
enum {
	CARLIGHTS_HEAD_ON = 1,   // Car+0x93c: UpdateHeadlightsAndHorn's lamps-on
	CARLIGHTS_BRAKING = 2,   // Car+0x944: UpdateBrakelightsState's brake lamp
	// A frontend car: flares only, no light on the road, and a softer inner layer
	// (RenderFEFlares, Speed.elf 0x80240550).
	CARLIGHTS_FRONTEND = 4,
	// Drawing into the road's reflection (reflection.h): flares use the reflection's fade
	// and visibility test.
	CARLIGHTS_REFLECTION = 8,
	// Light glow is switched off (g_LightGlowEnable 0): draw only the light on the road.
	CARLIGHTS_NO_FLARES = 16,
	// No wheel is down. The light on the road then fades from lying on the road to a flat
	// quad in the car's floor plane as the car rises.
	CARLIGHTS_AIRBORNE = 32,
	// The rear-view mirror: no light on the road, and a bigger inner headlight layer
	// (SPEED2.EXE FUN_0061ae90).
	CARLIGHTS_MIRROR = 64,
};

void carlights_set_log(void (*sink)(const char*));

// Loads CARLIGHTS.nfsl. False (and a log line) when it is missing or bad;
// every other call is then a no-op.
bool carlights_open(const char* path);
void carlights_close(void);

// Fills in a car's lamps and bulb colour from its assembled kit; clear removes them.
void carlights_setup(CarLights* l, const CarKitInfo* info);
void carlights_clear(CarLights* l);

// Once a frame, before the first carlights_draw: starts this frame's half of
// the vertex buffer, so every car drawn this frame keeps its vertices until
// the GPU has read them.
void carlights_frame(void);

// One car's flares and its headlights' light on the road, in the world pass
// after its body. `rot`/`origin` are the transform the body is drawn with;
// `flags` is CARLIGHTS_*, `gain` as carneon_light_env() takes it.
void carlights_draw(const CarLights* l, const C3D_Mtx* vp, const CarNeonView* v,
	const float rot[3][3], const float origin[3], u32 flags, const float gain[3]);

// The two spotlights a car adds to the light database each frame: one looking ahead in the
// bulb's colour (black with the lamps off), one a metre behind it looking back in red. They
// light other cars, never their own (UpdateCarDynamicLights, Speed.elf 0x80241650).
#define CARLIGHTS_DYNAMIC 2
void carlights_dynamic(const CarLights* l, const float rot[3][3], const float origin[3],
	u32 flags, LightDbLight out[CARLIGHTS_DYNAMIC]);

// Loads the flares of street lamps, signs, windows and props (TRACKS/L4RA/WORLD.NFSF, from
// tools/flare_pack.py). Optional: false and a log line without it, and the draw is then a
// no-op. Uses CARLIGHTS.nfsl's textures, so carlights_open() is needed too.
bool carlights_world_open(const char* path);
void carlights_world_close(void);

// Callback for the ground height at `pos`'s XY, nothing higher than pos[2]. False if there
// is no road there. Used for lamps' reflections and the cars' light on the road.
typedef bool (*CarLightsGround)(const float pos[3], float* outZ, void* ud);
void carlights_world_set_ground(CarLightsGround fn, void* ud);

// Callback telling which model a prop was drawn with this frame, so its flares match: 1 its
// A, 2 its B, 0 neither, -1 no such instance (world_instance_lod()). The prop is the one in
// `section` at translation `pos`. `ref` is a per-instance cache for the callback, zeroed
// at open.
typedef struct {
	u32 serial;
	Model3D* model;
	u32 inst;
} CarLightsInstRef;
typedef int (*CarLightsInstLod)(int section, const float pos[3], CarLightsInstRef* ref,
	void* ud);
void carlights_world_set_instances(CarLightsInstLod fn, void* ud);

// Sets a pool flare that belongs to no prop (the flag girl's, type 14). It is drawn in the
// main view until its slot (0..3) is set again or cleared with a NULL `pos`.
void carlights_pool_flare(int slot, int type, const float pos[3]);

// Advances the median poles' blinking lamps; `dt` is seconds of world time.
void carlights_world_tick(float dt);

// The player's car, whose headlights light the reflectors the props carry:
// its position and unit forward vector, or NULL for no car.
void carlights_world_set_car(const float pos[3], const float fwd[3]);

// Draws the world's flares for the loaded sections visible from the eye
// (world_visible_loaded()). `flags` 0 is the main view, which also draws the props' flares;
// CARLIGHTS_REFLECTION draws each lamp's mirror image in the wet road. Call after the cars'
// flares, with the same state (eRenderWorldLightFlares, Speed.elf 0x800cd1bc).
void carlights_world_draw(const C3D_Mtx* vp, const CarNeonView* v, const u16* sections,
	int n, u32 flags, const float gain[3]);

// Works out the player's headlight beam (projection, clip and colour) for
// model3d_set_headlight(). `rot`/`origin` are the car's. False if carlights_open() has not
// loaded the file or the car points straight down; the world then draws without it.
bool carlights_headlight(const CarLights* l, const float rot[3][3], const float origin[3],
	Model3DHeadlight* out);
