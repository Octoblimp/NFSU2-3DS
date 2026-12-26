// The mix map: what sets the volume and azimuth of every in-game sound (retail's
// NFSMixMap, Speed.elf 0x800B1FB0 on).
//
// The levels are not in the code that plays the sounds but in a data file,
// SOUND/MIXMAPS/MAPOUTPUT.mxb. For each "main map state" (Main, PlayerCar, AICar, ...) it
// describes a small signal network, run once a frame:
//   - data procs put a controller's output (a slider, the revs, ...) through a curve
//   - MixCtls turn those into a level in hundredths of a dB
//   - event MixCtls are envelopes that a trigger starts (the pause, a line of speech)
//   - 3D MixCtls attenuate and pan by an object's distance and angle from the camera
//   - sub and master channels add all of it up
// A master channel writes words of Q15 volume | azimuth << 16, which the sound it feeds
// reads with mixmapQ15 / mixmapAzim.
//
// The whole runtime is ported and runs the PC's file. States that several things share (an
// opponent, a traffic car, a collision, ...) have a fixed number of copies, MIXMAP_*_COPIES.
// The controllers that feed the map and the sounds that read it are "objects" with retail
// IDs; the port has those listed below, written by enginectl.c, carsfx.c, colsfx.c and
// envsfx.c. Any other object the file names reads as 0 (see s_stub in mixmap.c), and a
// master channel that feeds one is not run.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Loads and builds the map. If the file is missing or malformed it returns false, and the
// readers below give full volume, straight ahead.
bool mixmapInit(const char* mxbPath);
void mixmapShutdown(void);
bool mixmapReady(void);

// What the map needs from the game each frame.
typedef struct {
	float camEye[3];   // SndCamera: the camera's position and the point it looks at
	float camLook[3];
	float carPos[3];   // the player car's position and forward axis
	float carFwd[3];
	int   povType;     // CARDB_POV_* of the view in use
	int   zone;        // the player's zone; 6 and 7 are the crash and jump cameras
	bool  paused;      // the pause menu is up
} MixMapIn;

// Runs one frame: the controllers this file owns, then the map (EAXSound::Update's order).
// `dt` is real time and must keep running while paused, as the pause has a fade of its own.
void mixmapUpdate(const MixMapIn* in, float dt);

// The sounds the map feeds, by their retail ID.
#define MIXMAP_SFX_MUSIC        0x40000000u   // SFXObj_Music, Main state
#define MIXMAP_SFX_COMMON       0x40000040u   // SFX_Common, Main state
#define MIXMAP_SFX_FRONTEND     0x40000060u   // EAXFrontEnd's FE object, Main state
#define MIXMAP_SFX_PLAYERENGINE 0x40010000u   // CARSFX_PlayerEngine, PlayerCar state
#define MIXMAP_SFX_SHIFT        0x40010010u   // CARSFX_Shift, PlayerCar state
#define MIXMAP_SFX_TURBO        0x40010020u   // CARSFX_Turbo, PlayerCar state
#define MIXMAP_SFX_NITROUS      0x40010030u   // CARSFX_Nitrous, PlayerCar state
#define MIXMAP_SFX_SPARKCHATTER 0x40010040u   // CARSFX_SparkChatter, PlayerCar state
#define MIXMAP_SFX_SKIDS        0x40010050u   // CARSFX_Skids, PlayerCar state
#define MIXMAP_SFX_ROADNOISE    0x40010060u   // CARSFX_RoadNoise, PlayerCar state
#define MIXMAP_SFX_WINDNOISE    0x40010070u   // CARSFX_WindNoise, PlayerCar state
#define MIXMAP_SFX_RAIN         0x40010090u   // CARSFX_Rain, PlayerCar state
#define MIXMAP_SFX_HYDRAULICS   0x40010080u   // CARSFX_Hydraulics, PlayerCar state
#define MIXMAP_SFX_WINDWEATHER  0x400100a0u   // CARSFX_WindWeather, PlayerCar state
#define MIXMAP_SFX_BOTTOMOUT    0x400100b0u   // CARSFX_BottomOut, PlayerCar state
#define MIXMAP_SFX_DRIVEBY      0x400100c0u   // CARSFX_DriveBy, PlayerCar state
#define MIXMAP_SFX_AIENGINE     0x40020000u   // CARSFX_AIEngine, AICar state (copy 0)
#define MIXMAP_SFX_AISTEREO     0x400200f0u   // CARSFX_Stereo, AICar state (copy 0)
#define MIXMAP_SFX_COLLISION    0x40050000u   // SFXObj_Collision, Collision state (copy 0)
#define MIXMAP_SFX_WOOSH        0x40060000u   // SFXObj_Woosh, DriveBy state (copy 0)
#define MIXMAP_SFX_TRAFFICENGINE 0x40030000u  // CARSFX_TrafficEngine, Traffic state (copy 0)
#define MIXMAP_SFX_TRAFFICWOOSH 0x40030010u   // CARSFX_TrafficWoosh, Traffic state (copy 0)
#define MIXMAP_SFX_TRAFFICHORN  0x40030020u   // CARSFX_TrafficHorn, Traffic state (copy 0)
#define MIXMAP_SFX_TRAFFICSTEREO 0x40030030u  // CARSFX_Stereo, Traffic state (copy 0)
#define MIXMAP_SFX_FOUNTAIN     0x40040000u   // SFXObj_Fountain, Fountain state (copy 0)
#define MIXMAP_SFX_PLANE        0x40070000u   // SFXObj_Plane, Plane state (copy 0)
#define MIXMAP_SFX_TRAIN        0x40080000u   // SFXObj_Train, Train state (copy 0)

// The controllers whose outputs the map reads; PlayerCar state unless noted.
#define MIXMAP_CTL_PHYSICS     0x60010000u
#define MIXMAP_CTL_SHIFTING    0x60010030u
#define MIXMAP_CTL_ACCELTRANS  0x60010040u
#define MIXMAP_CTL_ENGINE      0x60010050u
#define MIXMAP_CTL_HYBRIDMOTOR 0x60010060u
#define MIXMAP_CTL_3DCARPOS    0x60010080u
#define MIXMAP_CTL_TUNNEL      0x60010070u
#define MIXMAP_CTL_3DTUNNELPOS 0x600100a0u
#define MIXMAP_CTL_SKID        0x60010020u
#define MIXMAP_CTL_3DRWHEELPOS 0x600100b0u
#define MIXMAP_CTL_3DLWHEELPOS 0x600100c0u
#define MIXMAP_CTL_AI3DCARPOS  0x60020080u   // AICar state (copy 0)
#define MIXMAP_CTL_3DCOLPOS    0x60050000u   // Collision state (copy 0)
#define MIXMAP_CTL_3DSCRAPEPOS 0x60050010u   // Collision state (copy 0)
#define MIXMAP_CTL_3DWOOSHPOS  0x60060000u   // DriveBy state (copy 0)
#define MIXMAP_CTL_3DTRAFFICPOS 0x60030000u  // Traffic state (copy 0)
#define MIXMAP_CTL_3DFOUNTAINPOS 0x60040000u // Fountain state (copy 0)
#define MIXMAP_CTL_3DENVIROPOS 0x60070000u   // Plane state (copy 0): SFXCTL_3DEnviroObjPos
#define MIXMAP_CTL_3DTRAINPOS  0x60080000u   // Train state (copy 0)

// An ID holds its state in bits 16..23 and the copy in bits 11..15. This turns a PlayerCar
// ID into the same object of opponent `copy`.
#define MIXMAP_AICAR_ID(id, copy) \
	(((uint32_t)(id) & 0xff00ffffu) | 0x00020000u | ((uint32_t)(copy) << 11))
#define MIXMAP_AI_COPIES 5
// The same object in another copy of its state, from its copy 0 ID.
#define MIXMAP_COPY_ID(id, copy) ((uint32_t)(id) | ((uint32_t)(copy) << 11))
// How many copies of each state there are, as retail's managers make them (their
// EnterWorld: DriveBy 0x800AAAB8, Traffic 0x800A9D20, Fountain 0x800AB6B0, Plane 0x800AAD5C,
// Train 0x800AB270).
#define MIXMAP_COL_COPIES 5
#define MIXMAP_DRIVEBY_COPIES 4
#define MIXMAP_TRAFFIC_COPIES 6
#define MIXMAP_FOUNTAIN_COPIES 4
#define MIXMAP_PLANE_COPIES 3
#define MIXMAP_TRAIN_COPIES 6
// An object's 16 output words, which its controller writes and the map reads. NULL if the
// port has no such object. Valid whether or not the map loaded; mixmapInit clears them.
int32_t* mixmapObjOut(uint32_t id);

// Tells a 3D position controller where its object is this frame, in world space (only x and
// y are used). NULL detaches it: its outputs then hold until a position comes.
void mixmapSetObjPos(uint32_t id, const float pos[3]);

// Channel `ch`'s volume slider times the master's, Q15: 1 speech, 2 game music, 3 menu
// music, 4 effects, 5 engine, 6 tires (EAXSound::GetMasterVolume 0x8007B23C).
int32_t mixmapMasterVolume(int ch);

// The map's curves and its dB conversion, for controllers that use them too (NFSMixShape's
// GetCurveOutput 0x800B5AEC and GetQ15FromHundredthsdB 0x800B592C). See curveOut.
int32_t mixmapCurveOut(int t, int32_t x, bool dB);
int32_t mixmapQ15FromDb(int32_t x);

// The volume (Q15) and azimuth (0x10000 a full turn) of a sound's output `slot`; 0 if the
// map has nothing there. With no map loaded, 0x7fff and 0 (SFX_Base::GetQ15Output
// 0x800BE8B0, GetAzimOutput 0x800BE8D8).
int32_t mixmapQ15(uint32_t sfxId, int slot);
int32_t mixmapAzim(uint32_t sfxId, int slot);

// The pitch factor for a 3D position controller's object coming or going, 0.8..1.2; `which`
// says how strongly that kind of sound takes it. 0 while paused, as retail; 1 without the
// map or for an unknown controller (SFXCTL_3DObjPos::GenDopplerFactor 0x80097C5C).
#define MIXMAP_DOPPLER_TRAFFICHORN   0
#define MIXMAP_DOPPLER_TRAFFICENGINE 1
#define MIXMAP_DOPPLER_AIENGINE      2
#define MIXMAP_DOPPLER_PLANE         5
float mixmapDoppler(uint32_t ctlId, int which);
