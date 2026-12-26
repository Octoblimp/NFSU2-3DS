#pragma once
#include <3ds.h>
#include <stdbool.h>

// The PC's display settings: the Display and Customize pages' values, the six
// Level of Detail presets, the caps that hide or limit a setting, and the file
// the values are kept in.
//
// SPEED2.EXE keeps them in one 0x78-byte block at 0x870CB0, a u32 per value, with
// g_PerformanceLevel apart at 0x87099C, and stores each as a REG_DWORD under
// HKLM\Software\EA Games\Need for Speed Underground 2 (load FUN_005BEA20, save
// FUN_005BEEA0). On the PC they belong to the machine, not to a profile.
//
// PORT: a 3DS has no registry, so each profile keeps them in a text file beside
// its save, <save>.display, a "name=value" line per value under the registry's
// own names. tools/display_from_registry.ps1 makes the file from a PC's
// registry. The stereoscopic 3D settings, which the PC does not have, go in the
// same file under names of their own.

// The block, offset for offset.
typedef struct {
	u32 version;      // +0x00 VERSION, 1
	u32 size;         // +0x04 SIZE, 0x78
	u32 envmap;       // +0x08 g_CarEnvironmentMapEnable: 1 one cube face a frame,
	                  //       2 faces 0 and 4 and one more, 3 all six
	u32 envUpdate;    // +0x0C g_CarEnvironmentMapUpdateData: scenery in the faces
	u32 shadow;       // +0x10 g_CarShadowEnable 0..2
	u32 headlight;    // +0x14 g_CarHeadlightEnable
	u32 carLighting;  // +0x18 g_CarLightingEnable, capped 0 on every card
	u32 carDamage;    // +0x1C g_CarDamageEnable, capped 0 on every PC card; the
	                  //       port's Car Damage row (options.h)
	u32 crowd;        // +0x20 g_CrowdEnable
	u32 roadRefl;     // +0x24 g_RoadReflectionEnable 0..3
	u32 fog;          // +0x28 g_FogEnable
	u32 motionBlur;   // +0x2C g_MotionBlurEnable
	u32 lightStreaks; // +0x30 g_LightStreaksEnable
	u32 lightGlow;    // +0x34 g_LightGlowEnable
	u32 animTex;      // +0x38 g_AnimatedTextureEnable
	u32 particles;    // +0x3C g_ParticleSystemEnable
	u32 dof;          // +0x40 g_DepthOfFieldEnable
	u32 worldLod;     // +0x44 g_WorldLodLevel 0..3 (FUN_005BE1C0: 3 reads as 2)
	u32 carLod;       // +0x48 g_CarLodLevel 0 Low / 1 High
	u32 overBright;   // +0x4C g_OverBrightEnable
	u32 bleach;       // +0x50 g_BleachByPassEnable
	u32 tinting;      // +0x54 g_TintingEnable
	u32 fsaa;         // +0x58 g_FSAALevel
	u32 horizonFog;   // +0x5C g_HorizonFogEnable
	u32 rain;         // +0x60 g_RainEnable
	u32 u64;          // +0x64 no name in the registry and no menu row; purpose unknown
	u32 texFilter;    // +0x68 g_TextureFiltering 0 point / 1 bilinear / 2 anisotropic
	u32 racingRes;    // +0x6C g_RacingResolution, the Resolution row's mode index:
	                  //       PORT DISPLAY_RES_400 or DISPLAY_RES_AUTO
	u32 notFirstTime; // +0x70 NotFirstTime: 0 runs the first-run pick
	u32 vsync;        // +0x74 g_VSyncOn
} DisplayBlock;

_Static_assert(sizeof(DisplayBlock) == 0x78, "the display block is 0x78 bytes");

// The block's values as an array, for the caps and the file: value i is the
// u32 at +0x08 + 4 i, the slot the caps table at 0x8764D0 mirrors.
#define DISPLAY_FIRST_VALUE 2 // u32 index of envmap
#define DISPLAY_CAPPED      25 // envmap .. texFilter, the caps FUN_005BE690 reads

// Everything the settings file holds.
typedef struct {
	DisplayBlock b;
	u32 performanceLevel; // g_PerformanceLevel, 0x87099C: Level of Detail 0..5

	// PORT: stereoscopic 3D, which the PC does not have. The hardware slider
	// still sets how much of it shows; these set the most it can be.
	u32 stereo;       // 0 Off: the top screen is drawn once, the slider ignored
	u32 stereoDepth;  // 0..DISPLAY_STEREO_STEPS: the eyes' separation at full slider
	u32 stereoFocus;  // 0..DISPLAY_STEREO_STEPS: how far ahead the screen's plane sits
	u32 stereoHud;    // 0..DISPLAY_STEREO_STEPS: how far the HUD stands out of the screen
	u32 stereoStyle;  // DISPLAY_STEREO_INTO or DISPLAY_STEREO_POP
} DisplaySettings;

// The 3-D Style row. INTO puts the picture behind the screen, with the car at the
// glass and the street going in; POP has the car and the road near it standing in
// front of the glass (stereo.c).
#define DISPLAY_STEREO_INTO 0
#define DISPLAY_STEREO_POP  1

// The Resolution row's two modes (PORT; the PC's are its card's): the top
// screen at 400x240 always, or Auto -- 800x240 while the 3-D is not showing
// (3-D off, or the slider down) and 400x240 stereo while it is, as the
// hardware has no stereo in its 800-wide mode (stereo.c).
#define DISPLAY_RES_400  0
#define DISPLAY_RES_AUTO 1

#define DISPLAY_STEREO_STEPS 10   // the top of each stereo slider
#define DISPLAY_LEVEL_MAX 5       // the top Level of Detail

// The settings every draw reads. A profile's load fills it; with no profile it
// holds the first-run pick.
extern DisplaySettings g_display;

// The block's defaults: everything 0 but VERSION, SIZE, animTex, +0x64 and
// texFilter, plus the PORT stereo defaults (retail FUN_005B7600).
void display_default(DisplaySettings* d);

// PORT: the stereo fields' defaults alone -- 3-D on, full depth, focus and
// HUD half way.
void display_default_stereo(DisplaySettings* d);

// Sets the values from the Level of Detail preset for d->performanceLevel, then
// clamps them. The Level of Detail slider runs this (retail FUN_005BE9F0).
void display_apply_level(DisplaySettings* d);

// Lowers every value to this port's cap (retail FUN_005BE690).
void display_clamp(DisplaySettings* d);

// The settings a new profile starts with, and what Default Settings restores: a
// level, its preset, the clamp (retail FUN_005CEC90). The PC takes the level from
// a benchmark of the card; the 3DS has one GPU, so it is a constant.
#define DISPLAY_FIRST_RUN_LEVEL 3
void display_first_run(DisplaySettings* d);

// The cap of block value `index` (DISPLAY_FIRST_VALUE .. +DISPLAY_CAPPED-1,
// in u32s from the block's start): the highest value this port draws. A
// Customize row exists only when its value's cap is non-zero, as on the PC.
u32 display_cap(int index);
// Block value `index`, counted the same way, for reading or writing.
u32* display_value(DisplaySettings* d, int index);

// Reads <savePath>.display into `d`, clamped. A missing or unusable file gives
// the defaults and the first-run pick instead. True when the file was read.
bool display_load(DisplaySettings* d, const char* savePath);

// Writes `d` to <savePath>.display, through a .tmp file and a rename.
bool display_save(const DisplaySettings* d, const char* savePath);

// One line for the debug log: the level and every non-zero value.
void display_describe(const DisplaySettings* d, char* out, int outSize);

// The value index (for display_value) of a name display_describe() prints,
// "envUpd" or "roadRefl"; -1 for none.
int display_index_named(const char* name);
