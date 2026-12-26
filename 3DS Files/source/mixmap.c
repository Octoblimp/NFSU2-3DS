// The mix map's runtime: loads MAPOUTPUT.mxb, builds its network and runs it every frame.
// See mixmap.h for what it is.
//
// The structs note the retail offsets of their fields. The PC's file is little-endian like
// the 3DS, so its records are read in place; "GC's halfword at +n" marks where the
// GameCube reads half of a big-endian word and the port takes the matching half.
//
// Units: levels are hundredths of a dB (0 full, -10000 silent), gains Q15 (0x7fff full).
#include "mixmap.h"

#include "audio.h"
#include "cardb.h"
#include "dbglog.h"
#include "mixmap_tables.h"
#include "speech.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// printf to the debug log, tagged MIXMAP.
static void mixLog(const char* fmt, ...)
{
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	dbglog_line("MIXMAP ", b);
}

// ---------------------------------------------------------------- NFSMixShape

// Hundredths of a dB to a Q15 gain. The table covers one halving (6.02 dB), the rest is
// shifts; a gain under 0x32 becomes silence (GetQ15FromHundredthsdB 0x800B592C).
static int32_t q15FromDb(int32_t x)
{
	if (x == 0) return 0x7fff;
	// PORT: guard. Retail only passes x <= 0; a positive one would read past its table.
	if (x > 0) return 0x7fff;
	const int32_t q = x / 602;          // truncates toward 0, as divw does
	const int32_t shift = -q;
	const int32_t rem = q * 602 - x;    // 0 .. 601
	// sraw by 32 or more leaves 0, which C does not promise.
	const int32_t v = shift > 30 ? 0 : (int32_t)kMixDbToQ15[601 - rem] >> shift;
	return v < 0x32 ? 0 : v;
}

// The reverse, Q15 to hundredths of a dB: the top set bit picks the octave and the nine bits
// below it the table entry (GetdBFromQ15 0x800B599C).
static int32_t dbFromQ15(int32_t p)
{
	static const int32_t kFill[12] = {   // 0x8031FF50
		0, 1, 3, 7, 0xf, 0x1f, 0x3f, 0x7f, 0xff, 0x1ff, 0x3ff, 0x7ff
	};
	// PORT: guard. Retail's index would run off its table outside 0..0x7fff.
	if (p <= 0) return -10000;
	if (p > 0x7fff) p = 0x7fff;
	int n = 0;
	while (n < 15 && !(p & (0x4000 >> n))) n++;   // 0x4000 >> 15 is 0: n stops at 14
	if (n == 15) return -10000;
	const int32_t m = p - (0x4000 >> n);
	const int32_t idx = n < 5 ? m >> (5 - n) : (m << (n - 5)) | kFill[n - 5];
	const int32_t r = (int32_t)kMixQ15ToDb[idx] - (n + 1) * 602;
	return r > -10001 ? r : -10000;
}

// Mix curve `t` at x (0..0x7fff), as Q15 or, with `dB`, as hundredths of a dB. Curve 0 is a
// quarter cosine falling from full scale, 4 its mirror rising from 0, 2 and 6 their
// squares, 8 a straight line down. An odd curve is the even one below it run backwards, or
// in dB negated instead (GetCurveOutput 0x800B5AEC).
static int32_t curveOut(int t, int32_t x, bool dB)
{
	// PORT: guard, past this the tables end.
	if (x < 0) x = 0;
	if (x > 0x7fff) x = 0x7fff;
	for (;;) {
		const int32_t i = x >> 6;
		// Bit 5 is skipped, as in retail.
		const int32_t frac = ((x & 0x1f) << 9) | 0x3ff;
		int32_t v;
		switch (t) {
		case 0:
			v = kMixCos[i];
			if (v != 0) v += (((int32_t)kMixCos[i + 1] - v) * frac) >> 15;
			break;
		case 4: {
			const int32_t j = 0x1ff - i;
			v = (0x7fff - (int32_t)kMixCos[j]) +
			    ((((int32_t)kMixCos[j] - (int32_t)kMixCos[j + 1]) * frac) >> 15);
			break;
		}
		case 2:
			if (!dB) { v = curveOut(0, x, false); return (v * v) >> 15; }
			v = curveOut(0, x, true) * 2;
			return v > -0x2581 ? v : -10000;
		case 6:
			if (!dB) { v = curveOut(4, x, false); return (v * v) >> 15; }
			v = curveOut(4, x, true) * 2;
			return v < -0x2580 ? -10000 : v;
		case 8:
			return dB ? dbFromQ15(0x7fff - x) : 0x7fff - x;
		case 1: case 3: case 5: case 7: case 9:
			if (dB) return -curveOut(t - 1, x, true);
			t -= 1;
			x = 0x7fff - x;
			continue;
		default:
			return 0;
		}
		if (dB) {
			v = dbFromQ15(v);
			if (v < -0x2580) v = -10000;
		}
		return v;
	}
}

// A 3D control's attenuation in dB: two quadrants' distance curves, blended by the angle
// `az` into the first (0..0x3fff). Retail bug kept: both go through curve cA and cB is
// never used (GetAzimShapeOutput 0x800B5D34).
static int32_t azimShape(int cA, int cB, const int32_t x[2], int32_t az)
{
	(void)cB;
	const int32_t a = curveOut(cA, x[0], false);
	const int32_t b = az != 0 ? curveOut(cA, x[1], false) : 0x7fff;
	return dbFromQ15(((a * (0x7fff - az * 2)) >> 15) + ((b * az * 2) >> 15));
}

// Arc sine as a 16-bit angle (0x4000 a quarter turn), interpolated from a table of 12
// segments of 16 entries, each segment half as wide as the last toward x = 1 (bASin
// 0x800594C8).
static uint16_t bASin(float x)
{
	bool neg = false;
	if (x < 0.0f) { x = -x; neg = true; }
	if (x >= 1.0f) return neg ? 0xc000 : 0x4000;
	const int32_t xi = (int32_t)(x * 65536.0f);
	int32_t len = 0x8000, end = 0x8000, seg = 0;
	if (xi >= len) {
		for (int n = 0; n < 11; n++) {
			len >>= 1;
			seg++;
			end += len;
			if (xi < end) break;
		}
	}
	const int32_t start = end - len;
	const int32_t sub = (xi - start) >> (11 - seg);
	const int32_t x0 = start + sub * (len >> 4);
	const MixASinEntry* e = &kMixASin[seg * 16 + sub];
	const float dx = x - (float)x0 * (1.0f / 65536.0f);
	uint16_t r = (uint16_t)(e->angle + (int32_t)(dx * e->slope * 65536.0f));
	return neg ? (uint16_t)-r : r;
}

// ---------------------------------------------------------------- objects
//
// The controllers (SFXCTL, IDs 0x6...) whose outputs the map reads and the sounds (SFX, IDs
// 0x4...) it feeds. An ID is the class, the state in bits 16..23, the copy in 11..15, the
// object in 4..10 and an output or slot in 0..3. Retail looks them up through its state
// managers (EAXSound 0x8007B118, 0x8007B1A4); the port keeps them all in s_obj.

typedef struct {
	uint32_t    id;         // retail ID, its low 4 bits 0
	const char* name;       // for the log
	int32_t     out[16];    // +4: its outputs
	int32_t*    slot[16];   // +0x58: a sound's output words, in its master channel's block
	int32_t     f98;        // +0x98: a sound's master channel base, 0 when it has 3D inputs
	float       pos[2];     // +0x78: a 3D position controller's object, world x and y
	// A 3D position controller's Doppler state, see dopplerUpdate.
	float       dopCur, dopPrev;  // +0xA0 / +0xA4: distance now and last frame, -1 none yet
	float       dopHist[4];       // +0xA8: the last four pitch factors
	uint8_t     dopN, dopI;       // how many of them there are, and the next to write
	float       dopAvg;           // +0xB4: their mean
	bool        noPos;      // nothing attached (retail's NULL +0x70): the outputs hold
} MixObj;

// Indices into s_obj, whose rows must stay in this order. Objects of a state with copies
// take one row per copy.
enum {
	OBJ_MASTERVOL, OBJ_MUSIC, OBJ_SPEECH, OBJ_3DCARPOS, OBJ_NITROUS,
	OBJ_PHYSICS, OBJ_SHIFTING, OBJ_ACCELTRANS, OBJ_ENGINE, OBJ_HYBRIDMOTOR, OBJ_PLAYERENGINE,
	OBJ_SHIFT, OBJ_TURBO, OBJ_SKIDCTL, OBJ_RWHEELPOS, OBJ_LWHEELPOS, OBJ_SKIDS,
	OBJ_ROADNOISE, OBJ_WINDNOISE, OBJ_BOTTOMOUT, OBJ_TUNNEL, OBJ_3DTUNNELPOS, OBJ_DRIVEBY,
	OBJ_WINDWEATHER, OBJ_SPARKCHATTER, OBJ_COMMON, OBJ_RAIN, OBJ_HYDRAULICS,
	OBJ_AI3DCARPOS,                                  // AICar state
	OBJ_AIENGINE = OBJ_AI3DCARPOS + MIXMAP_AI_COPIES,
	OBJ_AITURBO = OBJ_AIENGINE + MIXMAP_AI_COPIES,
	OBJ_AINITROUS = OBJ_AITURBO + MIXMAP_AI_COPIES,
	OBJ_AISKIDS = OBJ_AINITROUS + MIXMAP_AI_COPIES,
	OBJ_AISTEREO = OBJ_AISKIDS + MIXMAP_AI_COPIES,
	OBJ_COLLISION = OBJ_AISTEREO + MIXMAP_AI_COPIES, // Collision state
	OBJ_3DCOLPOS = OBJ_COLLISION + MIXMAP_COL_COPIES,
	OBJ_3DSCRAPEPOS = OBJ_3DCOLPOS + MIXMAP_COL_COPIES,
	OBJ_WOOSH = OBJ_3DSCRAPEPOS + MIXMAP_COL_COPIES,   // DriveBy state
	OBJ_3DWOOSHPOS = OBJ_WOOSH + MIXMAP_DRIVEBY_COPIES,
	OBJ_3DTRAFFICPOS = OBJ_3DWOOSHPOS + MIXMAP_DRIVEBY_COPIES,   // Traffic state
	OBJ_TRAFFICENGINE = OBJ_3DTRAFFICPOS + MIXMAP_TRAFFIC_COPIES,
	OBJ_TRAFFICWOOSH = OBJ_TRAFFICENGINE + MIXMAP_TRAFFIC_COPIES,
	OBJ_TRAFFICHORN = OBJ_TRAFFICWOOSH + MIXMAP_TRAFFIC_COPIES,
	OBJ_TRAFFICSTEREO = OBJ_TRAFFICHORN + MIXMAP_TRAFFIC_COPIES,
	OBJ_FOUNTAIN = OBJ_TRAFFICSTEREO + MIXMAP_TRAFFIC_COPIES,   // Fountain, Plane, Train states
	OBJ_3DFOUNTAINPOS = OBJ_FOUNTAIN + MIXMAP_FOUNTAIN_COPIES,
	OBJ_PLANE = OBJ_3DFOUNTAINPOS + MIXMAP_FOUNTAIN_COPIES,
	OBJ_3DPLANEPOS = OBJ_PLANE + MIXMAP_PLANE_COPIES,
	OBJ_TRAIN = OBJ_3DPLANEPOS + MIXMAP_PLANE_COPIES,
	OBJ_3DTRAINPOS = OBJ_TRAIN + MIXMAP_TRAIN_COPIES,
	OBJ_FRONTEND = OBJ_3DTRAINPOS + MIXMAP_TRAIN_COPIES,   // Main state, EAXFrontEnd's
	OBJ_COUNT
};

// All the objects the port has. The controllers in enginectl.c and carsfx.c write their
// outputs here through mixmapObjOut; this file fills in MasterVol, Shifting, Speech and the
// 3D positions.
static MixObj s_obj[OBJ_COUNT] = {
	{ 0x60000000u, "SFXCTL_MasterVol" },     // Main state, SFXCTL 0
	{ 0x40000000u, "SFXObj_Music" },         // Main state, SFX 0 (reads only: its UpdateParams 0x800BEA64 is empty)
	{ 0x40000010u, "SFXObj_Speech" },        // Main state, SFX 1
	{ 0x60010080u, "SFXCTL_3DCarPos" },      // PlayerCar state, SFXCTL 8
	{ 0x40010030u, "CARSFX_Nitrous" },       // PlayerCar state, SFX 3
	{ 0x60010000u, "SFXCTL_Physics" },       // PlayerCar state, SFXCTL 0
	{ 0x60010030u, "SFXCTL_Shifting" },      // PlayerCar state, SFXCTL 3
	{ 0x60010040u, "SFXCTL_AccelTrans" },    // PlayerCar state, SFXCTL 4
	{ 0x60010050u, "SFXCTL_Engine" },        // PlayerCar state, SFXCTL 5
	{ 0x60010060u, "SFXCTL_HybridMotor" },   // PlayerCar state, SFXCTL 6
	{ 0x40010000u, "CARSFX_PlayerEngine" },  // PlayerCar state, SFX 0
	{ 0x40010010u, "CARSFX_Shift" },         // PlayerCar state, SFX 1
	{ 0x40010020u, "CARSFX_Turbo" },         // PlayerCar state, SFX 2
	{ 0x60010020u, "SFXCTL_Skid" },          // PlayerCar state, SFXCTL 2 (carsfx.c writes it)
	{ 0x600100b0u, "SFXCTL_3DRightWheelPos" }, // PlayerCar state, SFXCTL 11
	{ 0x600100c0u, "SFXCTL_3DLeftWheelPos" },  // PlayerCar state, SFXCTL 12
	{ 0x40010050u, "CARSFX_Skids" },         // PlayerCar state, SFX 5
	{ 0x40010060u, "CARSFX_RoadNoise" },     // PlayerCar state, SFX 6
	{ 0x40010070u, "CARSFX_WindNoise" },     // PlayerCar state, SFX 7
	{ 0x400100b0u, "CARSFX_BottomOut" },     // PlayerCar state, SFX 11
	{ 0x60010070u, "SFXCTL_Tunnel" },        // PlayerCar state, SFXCTL 7 (carsfx.c writes it)
	{ 0x600100a0u, "SFXCTL_3DTunnelPos" },   // PlayerCar state, SFXCTL 10
	{ 0x400100c0u, "CARSFX_DriveBy" },       // PlayerCar state, SFX 12
	{ 0x400100a0u, "CARSFX_WindWeather" },   // PlayerCar state, SFX 10
	{ 0x40010040u, "CARSFX_SparkChatter" },  // PlayerCar state, SFX 4
	{ 0x40000040u, "SFX_Common" },           // Main state, SFX 4 (its FX_Camera, colsfx.c)
	{ 0x40010090u, "CARSFX_Rain" },          // PlayerCar state, SFX 9
	{ 0x40010080u, "CARSFX_Hydraulics" },    // PlayerCar state, SFX 8
	// AICar state (2), a copy per opponent. Its Turbo, Nitrous and Skids are the player
	// car's classes, which CreateSFX falls back to.
	{ 0x60020080u, "SFXCTL_3DCarPos (AI 0)" },
	{ 0x60020880u, "SFXCTL_3DCarPos (AI 1)" },
	{ 0x60021080u, "SFXCTL_3DCarPos (AI 2)" },
	{ 0x60021880u, "SFXCTL_3DCarPos (AI 3)" },
	{ 0x60022080u, "SFXCTL_3DCarPos (AI 4)" },
	{ 0x40020000u, "CARSFX_AIEngine (AI 0)" },
	{ 0x40020800u, "CARSFX_AIEngine (AI 1)" },
	{ 0x40021000u, "CARSFX_AIEngine (AI 2)" },
	{ 0x40021800u, "CARSFX_AIEngine (AI 3)" },
	{ 0x40022000u, "CARSFX_AIEngine (AI 4)" },
	{ 0x40020020u, "CARSFX_Turbo (AI 0)" },
	{ 0x40020820u, "CARSFX_Turbo (AI 1)" },
	{ 0x40021020u, "CARSFX_Turbo (AI 2)" },
	{ 0x40021820u, "CARSFX_Turbo (AI 3)" },
	{ 0x40022020u, "CARSFX_Turbo (AI 4)" },
	{ 0x40020030u, "CARSFX_Nitrous (AI 0)" },
	{ 0x40020830u, "CARSFX_Nitrous (AI 1)" },
	{ 0x40021030u, "CARSFX_Nitrous (AI 2)" },
	{ 0x40021830u, "CARSFX_Nitrous (AI 3)" },
	{ 0x40022030u, "CARSFX_Nitrous (AI 4)" },
	{ 0x40020050u, "CARSFX_Skids (AI 0)" },
	{ 0x40020850u, "CARSFX_Skids (AI 1)" },
	{ 0x40021050u, "CARSFX_Skids (AI 2)" },
	{ 0x40021850u, "CARSFX_Skids (AI 3)" },
	{ 0x40022050u, "CARSFX_Skids (AI 4)" },
	{ 0x400200f0u, "CARSFX_Stereo (AI 0)" },
	{ 0x400208f0u, "CARSFX_Stereo (AI 1)" },
	{ 0x400210f0u, "CARSFX_Stereo (AI 2)" },
	{ 0x400218f0u, "CARSFX_Stereo (AI 3)" },
	{ 0x400220f0u, "CARSFX_Stereo (AI 4)" },
	// Collision state (5), a copy per collision sound at once (colsfx.c): the sound, where
	// the impact was and where the scrape is.
	{ 0x40050000u, "SFXObj_Collision (0)" },
	{ 0x40050800u, "SFXObj_Collision (1)" },
	{ 0x40051000u, "SFXObj_Collision (2)" },
	{ 0x40051800u, "SFXObj_Collision (3)" },
	{ 0x40052000u, "SFXObj_Collision (4)" },
	{ 0x60050000u, "SFXCTL_3DColPos (0)" },
	{ 0x60050800u, "SFXCTL_3DColPos (1)" },
	{ 0x60051000u, "SFXCTL_3DColPos (2)" },
	{ 0x60051800u, "SFXCTL_3DColPos (3)" },
	{ 0x60052000u, "SFXCTL_3DColPos (4)" },
	{ 0x60050010u, "SFXCTL_3DScrapePos (0)" },
	{ 0x60050810u, "SFXCTL_3DScrapePos (1)" },
	{ 0x60051010u, "SFXCTL_3DScrapePos (2)" },
	{ 0x60051810u, "SFXCTL_3DScrapePos (3)" },
	{ 0x60052010u, "SFXCTL_3DScrapePos (4)" },
	// DriveBy state (6), a copy per woosh at once (carsfx.c): the sound, and where its lamp
	// post or passing car is.
	{ 0x40060000u, "SFXObj_Woosh (0)" },
	{ 0x40060800u, "SFXObj_Woosh (1)" },
	{ 0x40061000u, "SFXObj_Woosh (2)" },
	{ 0x40061800u, "SFXObj_Woosh (3)" },
	{ 0x60060000u, "SFXCTL_3DWooshPos (0)" },
	{ 0x60060800u, "SFXCTL_3DWooshPos (1)" },
	{ 0x60061000u, "SFXCTL_3DWooshPos (2)" },
	{ 0x60061800u, "SFXCTL_3DWooshPos (3)" },
	// Traffic state (3), a copy per traffic car close enough to be heard (carsfx.c).
	{ 0x60030000u, "SFXCTL_3DTrafficPos (0)" },
	{ 0x60030800u, "SFXCTL_3DTrafficPos (1)" },
	{ 0x60031000u, "SFXCTL_3DTrafficPos (2)" },
	{ 0x60031800u, "SFXCTL_3DTrafficPos (3)" },
	{ 0x60032000u, "SFXCTL_3DTrafficPos (4)" },
	{ 0x60032800u, "SFXCTL_3DTrafficPos (5)" },
	{ 0x40030000u, "CARSFX_TrafficEngine (0)" },
	{ 0x40030800u, "CARSFX_TrafficEngine (1)" },
	{ 0x40031000u, "CARSFX_TrafficEngine (2)" },
	{ 0x40031800u, "CARSFX_TrafficEngine (3)" },
	{ 0x40032000u, "CARSFX_TrafficEngine (4)" },
	{ 0x40032800u, "CARSFX_TrafficEngine (5)" },
	{ 0x40030010u, "CARSFX_TrafficWoosh (0)" },
	{ 0x40030810u, "CARSFX_TrafficWoosh (1)" },
	{ 0x40031010u, "CARSFX_TrafficWoosh (2)" },
	{ 0x40031810u, "CARSFX_TrafficWoosh (3)" },
	{ 0x40032010u, "CARSFX_TrafficWoosh (4)" },
	{ 0x40032810u, "CARSFX_TrafficWoosh (5)" },
	{ 0x40030020u, "CARSFX_TrafficHorn (0)" },
	{ 0x40030820u, "CARSFX_TrafficHorn (1)" },
	{ 0x40031020u, "CARSFX_TrafficHorn (2)" },
	{ 0x40031820u, "CARSFX_TrafficHorn (3)" },
	{ 0x40032020u, "CARSFX_TrafficHorn (4)" },
	{ 0x40032820u, "CARSFX_TrafficHorn (5)" },
	{ 0x40030030u, "CARSFX_Stereo (traffic 0)" },
	{ 0x40030830u, "CARSFX_Stereo (traffic 1)" },
	{ 0x40031030u, "CARSFX_Stereo (traffic 2)" },
	{ 0x40031830u, "CARSFX_Stereo (traffic 3)" },
	{ 0x40032030u, "CARSFX_Stereo (traffic 4)" },
	{ 0x40032830u, "CARSFX_Stereo (traffic 5)" },
	// Fountain (4), Plane (7) and Train (8) states (envsfx.c).
	{ 0x40040000u, "SFXObj_Fountain (0)" },
	{ 0x40040800u, "SFXObj_Fountain (1)" },
	{ 0x40041000u, "SFXObj_Fountain (2)" },
	{ 0x40041800u, "SFXObj_Fountain (3)" },
	{ 0x60040000u, "SFXCTL_3DFountainPos (0)" },
	{ 0x60040800u, "SFXCTL_3DFountainPos (1)" },
	{ 0x60041000u, "SFXCTL_3DFountainPos (2)" },
	{ 0x60041800u, "SFXCTL_3DFountainPos (3)" },
	{ 0x40070000u, "SFXObj_Plane (0)" },
	{ 0x40070800u, "SFXObj_Plane (1)" },
	{ 0x40071000u, "SFXObj_Plane (2)" },
	{ 0x60070000u, "SFXCTL_3DEnviroObjPos (0)" },
	{ 0x60070800u, "SFXCTL_3DEnviroObjPos (1)" },
	{ 0x60071000u, "SFXCTL_3DEnviroObjPos (2)" },
	{ 0x40080000u, "SFXObj_Train (0)" },
	{ 0x40080800u, "SFXObj_Train (1)" },
	{ 0x40081000u, "SFXObj_Train (2)" },
	{ 0x40081800u, "SFXObj_Train (3)" },
	{ 0x40082000u, "SFXObj_Train (4)" },
	{ 0x40082800u, "SFXObj_Train (5)" },
	{ 0x60080000u, "SFXCTL_3DTrainObjPos (0)" },
	{ 0x60080800u, "SFXCTL_3DTrainObjPos (1)" },
	{ 0x60081000u, "SFXCTL_3DTrainObjPos (2)" },
	{ 0x60081800u, "SFXCTL_3DTrainObjPos (3)" },
	{ 0x60082000u, "SFXCTL_3DTrainObjPos (4)" },
	{ 0x60082800u, "SFXCTL_3DTrainObjPos (5)" },
	{ 0x40000060u, "SFXObj_FrontEnd" },    // Main state, SFX 6 (only reads: the purge's level)
};

// What a 3D position controller keeps past its four outputs: the camera it listens with
// (+0x30), and from its 3D control's camera record the farthest reach (+0x34) and the flags
// (+0x38).
enum { POS3D_CAMERA = 11, POS3D_MAXDIST = 12, POS3D_CAMFLAGS = 13 };

// Stands in for every object the port does not have, with all outputs 0 (not playing, no
// level), so that its envelopes stay idle. Retail always has the object. Its fallback for a
// missing one, nUnity, would be wrong here: as a trigger it holds an envelope on for good.
static MixObj s_stub = { 0, "(not ported)" };

static const int32_t s_unity = 0x7fff;   // retail's nUnity: a scale of 1
static const int32_t s_zero[2] = { 0, 0 };

// The object with this ID, whatever output its low bits name. NULL if the port has none.
static MixObj* objFind(uint32_t id)
{
	const uint32_t key = id & 0xe0fffff0u;
	for (int i = 0; i < OBJ_COUNT; i++)
		if (s_obj[i].id == key) return &s_obj[i];
	return NULL;
}

// The same, for reading: the stub if there is none.
static MixObj* objRead(uint32_t id)
{
	MixObj* o = objFind(id);
	return o ? o : &s_stub;
}

// ---------------------------------------------------------------- map pieces

// The network's nodes. They hold pointers to each other's outputs, set by connectState.

// Puts one input through a curve.
typedef struct {              // NFSMixDataProc
	uint32_t       id;        // +4: what it reads, its curve in bits 24..28
	int            curve;     // +0xC
	const int32_t* in;        // +0x10: the input, Q15
	int32_t        dB;        // +0x14: the result, in dB ...
	int32_t        q15;       // +0x18: ... and Q15
} DataProc;

// Turns its data proc's result into a level within a range.
typedef struct {              // NFSMixCtl
	const uint32_t* rec;      // +4: its record in the file
	uint32_t        id;       // +0xC
	uint32_t        scaleId;  // +0x10: what scales it
	DataProc*       dp;       // +0x18: its input
	int32_t         out;      // +0x1C, hundredths of a dB
	const int32_t*  scale;    // +0x20: scaleId's value
	int32_t         offset;   // +0x24, hundredths of a dB
	int32_t         ratio;    // +0x28: how far down the range goes, Q15
} MixCtl;

// An envelope that a trigger starts.
typedef struct {              // NFSEvtMixCtl
	int             active;   // +4: 1 if cut short or retriggered: it runs from `start` then
	int32_t         start;    // +8: the level it had got to
	const int32_t*  trig;     // +0xC: the trigger, on when not 0
	const int32_t*  scale;    // +0x10
	int32_t         range;    // +0x14: the level at full effect
	int32_t         out;      // +0x18, hundredths of a dB
	int32_t         env;      // +0x1C: Q15, 0 full effect, 0x7fff none
	const uint32_t* rec;      // +0x20
	float           timer;    // +0x24, ms since it started
	float           mark;     // +0x28, ms: when the trigger let go, 0 not yet
} EvtCtl;

// Attenuates and pans by where an object is from the camera or the car.
typedef struct {              // NFS3DMixCtl
	MixObj*         pos;      // +4: the 3D position controller it reads
	int32_t         shaped;   // +8: the last attenuation in reach, dB
	int32_t         out[2];   // +0x10 dB, +0x14 azimuth: what a master channel reads
	uint32_t        hdr;      // +0x1C: its record's header, with the copy's bits
	uint32_t        id;       // +0x20
	const uint32_t* cam;      // +0x24: the camera record in use
	const uint32_t* rec;      // +0x28: its record in the file
} Ctl3D;

// Adds its inputs up. A master channel also writes the result out for a sound.
typedef struct {              // NFSMixChannel / NFSMasterMixChannel
	int              connected;  // +4: inputs connected so far
	uint32_t         hdr;        // +8
	uint32_t         id;         // +0xC
	int32_t          value;      // +0x10, hundredths of a dB
	int32_t          base;       // +0x18: what the sum starts from
	int32_t          max;        // +0x1C: the limits it is held to
	int32_t          min;        // +0x20
	int              nFixed;     // +0x28: plain inputs, those of other states once per copy
	int              n3D;        // +0x2C: 3D control inputs
	int              nInputs;    // +0x30: inputs listed in the file
	const uint32_t*  inMap;      // +0x34: their IDs
	const int32_t**  fixed;      // +0x38: pointers to the plain inputs
	const int32_t**  in3D;       // +0x3C: and to the 3D ones, {dB, azimuth} each
	// Master channels only:
	uint32_t         outId;      // the sound it feeds
	int              group;      // +0x48: that sound's index among the state's
	int32_t*         block;      // +0x4C: its 16 output words; NULL if the port lacks it
	const uint32_t*  outMap;     // +0x50: a count, then one entry per word to write
	MixObj*          sfx;        // the port's: the sound, for the log
} Channel;

// One copy of one main map state: its part of the network.
typedef struct {              // NFSMixMapProc, one copy of one main map state
	bool            live;        // built
	int             state;       // +0x44
	int             copy;        // +0x50
	const uint8_t*  blk;         // +8: the state's block of the file
	int             nDp;  DataProc* dp;       // +0x58, +0x2C
	int             nCtl; MixCtl*   ctl;      // +0x5C, +0x20
	int             nEvt; EvtCtl*   evt;      // +0x64, +0x28
	int             n3D;  Ctl3D*    c3d;      // +0x60, +0x24
	int             nSub; Channel*  sub;      // +0x68, +0x30
	int             nMaster; Channel* master; // +0x6C, +0x34
	int             nGroups; int32_t* outBlock; // +0x40: 16 output words per sound fed
	const uint32_t* outMaps;     // the master channels' output maps, one after another
} MixState;

enum { MIX_STATES = 9 };

// By eMAINMAPSTATES; retail's managers are CSTATEMGR_<name>.
static const char* const kStateName[MIX_STATES] = {
	"Main", "PlayerCar", "AICar", "Traffic", "Fountain", "Collision", "DriveBy", "Plane", "Train"
};

// The most copies any state has, which sizes the state table.
#define MIX_MAX2(a, b) ((a) > (b) ? (a) : (b))
enum { MIX_COPIES = MIX_MAX2(MIX_MAX2(MIX_MAX2(MIX_MAX2(MIXMAP_AI_COPIES, MIXMAP_COL_COPIES),
	MIXMAP_DRIVEBY_COPIES), MIXMAP_TRAFFIC_COPIES), MIXMAP_TRAIN_COPIES) };

// The loaded map.
static struct {
	bool     ready;
	uint8_t* file;
	uint32_t size;
	int32_t  mapId;               // +0x2C: the file's own number, also in its IDs
	int      copies[MIX_STATES];  // +4
	MixState st[MIX_STATES][MIX_COPIES];
	float    reportIn;            // s until the next debug report
} s_map;

// The listener: the camera and the player's car, on the ground plane (SndCamera's camera 0).
static struct {
	float normCamDir[2], avgCamDir[2], worldCamPos[2], worldCarPos[2], normCarDir[2];
	float carPos[2];   // the player's 3DCarPos object's own position (+0x78)
	int   cur, prev;   // camera state now and last frame, see sndCameraUpdate
	bool  valid;       // set once a frame has run
} s_cam;

// ---------------------------------------------------------------- the file

// Whether `words` words from p on lie inside the file, word-aligned.
static bool span(const void* p, uint32_t words)
{
	const uint8_t* b = (const uint8_t*)p;
	return b >= s_map.file && ((uintptr_t)(b - s_map.file) & 3) == 0 &&
	       (uint32_t)(b - s_map.file) <= s_map.size &&
	       words <= (s_map.size - (uint32_t)(b - s_map.file)) / 4;
}

// Section `field` of a state's block: 1 MixCtls, 2 3D MixCtls, 3 sub channels, 4 master
// channels, 5 output maps, 6 event MixCtls. NULL if it has none or it does not fit.
static const uint32_t* section(const MixState* s, int field)
{
	const int32_t off = ((const int32_t*)s->blk)[field];
	if (off == -1) return NULL;
	const uint32_t* p = (const uint32_t*)(s->blk + off);
	// PORT: guard. A section has a four-word header, except the output maps, which
	// initMasterChannels measures entry by entry.
	return span(p, field == 5 ? 1 : 4) ? p : NULL;
}

// Copy `copy` of the state `id` names, or NULL if there is none.
static MixState* stateOf(uint32_t id, int copy)
{
	const uint32_t st = (id >> 16) & 0xff;
	if (st >= MIX_STATES || copy < 0 || copy >= s_map.copies[st] || !s_map.st[st][copy].live)
		return NULL;
	return &s_map.st[st][copy];
}

static int copiesOf(uint32_t st)
{
	return st < MIX_STATES ? s_map.copies[st] : 0;
}

// The part an ID names in a copy of its state, NULL if there is none
// (NFSMixMap::GetStateMixCtl and the ones after it, 0x800B5058 on).
static MixCtl* stateMixCtl(uint32_t id, int copy)
{
	MixState* s = stateOf(id, copy);
	return s && (int)(id & 0xff) < s->nCtl ? &s->ctl[id & 0xff] : NULL;
}

static EvtCtl* stateEvt(uint32_t id, int copy)
{
	MixState* s = stateOf(id, copy);
	return s && (int)(id & 0xff) < s->nEvt ? &s->evt[id & 0xff] : NULL;
}

static Channel* stateSub(uint32_t id, int copy)
{
	MixState* s = stateOf(id, copy);
	return s && (int)(id & 0xff) < s->nSub ? &s->sub[id & 0xff] : NULL;
}

static Channel* stateMaster(uint32_t id, int copy)
{
	MixState* s = stateOf(id, copy);
	return s && (int)(id & 0xff) < s->nMaster ? &s->master[id & 0xff] : NULL;
}

// The 3D control with this ID, else the one its low byte indexes. PORT: NULL past the end
// (Get3DMixCtl 0x800B2E44).
static Ctl3D* get3DMixCtl(MixState* s, uint32_t id)
{
	for (int i = 0; i < s->n3D; i++)
		if (s->c3d[i].id == id) return &s->c3d[i];
	return (int)(id & 0xff) < s->n3D ? &s->c3d[id & 0xff] : NULL;
}

// ---------------------------------------------------------------- creation

// Sets a data proc up from the ID of what it reads (NFSMixDataProc::Initialize 0x800B1D64).
static void dataProcInit(DataProc* d, uint32_t id)
{
	d->id = id;
	d->curve = (int)((id >> 24) & 0x1f);
	d->in = NULL;
	d->dB = 0;
	d->q15 = 0;
}

// Sets a MixCtl up. Record: +0 what its data proc reads, +4 the range, +8 the scale
// (NFSMixCtl::Initialize 0x800B1B98, GetMixScaleRatio 0x800B1C4C).
static void mixCtlInit(MixCtl* c, DataProc* d, const uint32_t* rec, int index, int32_t mapId)
{
	c->rec = rec;
	c->dp = d;
	c->scaleId = rec[2];
	c->out = 0;
	c->id = (rec[0] & 0x1fff0000u) | ((rec[0] >> 16) & 0xe000u) | (uint32_t)index |
	        ((uint32_t)mapId << 8);
	int32_t range;
	if (!(rec[1] & 0x8000u)) {
		c->offset = (int32_t)(rec[1] & 0x7fff);
		range = -c->offset;
	} else {
		c->offset = 0;
		range = (int32_t)((rec[1] & 0xffffu) | 0xffff0000u);   // GC's halfword at +6
	}
	c->ratio = 0x7fff - q15FromDb(range);
}

// Builds a state's MixCtls, each with a data proc of its own (CreateMixCtls 0x800B3300).
static bool createMixCtls(MixState* s)
{
	const uint32_t* sec = section(s, 1);
	if (!sec || (int32_t)sec[0] <= 0) return true;
	const int n = (int32_t)sec[0], nDp = (int32_t)sec[1], shared = (int32_t)sec[2];
	// Retail can share data procs with a master map; MAPOUTPUT does not use that.
	if (shared != 0 || nDp < n || !span(sec + 4, (uint32_t)n * 3)) {
		mixLog("%s: MixCtl section %d/%d/%d not as expected", kStateName[s->state], n, nDp, shared);
		return false;
	}
	s->ctl = calloc((size_t)n, sizeof(MixCtl));
	s->dp = calloc((size_t)nDp, sizeof(DataProc));
	if (!s->ctl || !s->dp) return false;
	const uint32_t* rec = sec + 4;
	for (int i = 0; i < n; i++, rec += 3) {
		DataProc* d = &s->dp[s->nDp++];
		dataProcInit(d, rec[0] | (s->copy ? (uint32_t)s->copy << 11 : 0));
		mixCtlInit(&s->ctl[s->nCtl++], d, rec, i, s_map.mapId);
	}
	return true;
}

// Sets a 3D control up. Record: a header with its camera count in bits 24..27, then that
// many six-word camera records, see ctl3DUpdate (NFS3DMixCtl::Initialize 0x800B5E08).
static void ctl3DInit(Ctl3D* c, const uint32_t* rec, uint32_t copyBits, int index)
{
	memset(c, 0, sizeof(*c));
	c->rec = rec;
	c->cam = rec + 1;
	c->hdr = copyBits | rec[0];
	c->id = (c->hdr & 0xff0000u) | copyBits | (uint32_t)index | 0x90000000u;
	c->out[0] = -10000;
}

// Builds a state's 3D controls.
static bool create3DMixCtls(MixState* s)
{
	const uint32_t* sec = section(s, 2);
	if (!sec || (int32_t)sec[0] <= 0) return true;
	const int n = (int32_t)sec[0];
	s->c3d = calloc((size_t)n, sizeof(Ctl3D));
	if (!s->c3d) return false;
	const uint32_t* rec = sec + 4;
	for (int i = 0; i < n; i++) {
		const uint32_t ncam = span(rec, 1) ? (rec[0] >> 24) & 0xf : 0;
		// PORT: guard. A control with no camera would read the next record as one.
		if (ncam == 0 || !span(rec, 1 + ncam * 6)) {
			mixLog("%s: 3D MixCtl %d malformed", kStateName[s->state], i);
			return false;
		}
		ctl3DInit(&s->c3d[s->n3D++], rec, (uint32_t)s->copy << 11, i);
		rec += 1 + ncam * 6;
	}
	return true;
}

// Builds a state's envelopes. Record: +0 its kind in bits 24..27, +4 the range, +8 the
// scale, +0xC the trigger, +0x10 / +0x14 / +0x18 the attack, sustain and release (60 Hz
// frames in bits 0..11, a curve in 12..15) (NFSEvtMixCtl::Initialize 0x800B6544).
static bool createEvtMixCtls(MixState* s)
{
	const uint32_t* sec = section(s, 6);
	if (!sec || (int32_t)sec[0] <= 0) return true;
	const int n = (int32_t)sec[0];
	if (!span(sec + 4, (uint32_t)n * 7)) return false;
	s->evt = calloc((size_t)n, sizeof(EvtCtl));
	if (!s->evt) return false;
	const uint32_t* rec = sec + 4;
	for (int i = 0; i < n; i++, rec += 7) {
		EvtCtl* e = &s->evt[s->nEvt++];
		e->rec = rec;
		e->timer = 0.0f;
		const uint32_t r = rec[1] & 0xffff;   // GC's halfword at +6
		e->range = r < 10001 ? (int32_t)r : (int32_t)(rec[1] | 0xffff0000u);
	}
	return true;
}

// Sets a channel up and returns where its record ends. Bit 28 of the header marks a sub
// channel. A master's record has its headroom (the upper half of +4) and the sound it feeds
// (+8), a sub's its ceiling and floor (the halves of +4); the inputs' IDs follow
// (NFSMixChannel::Initialize 0x800B1914, InitChannel 0x800B50F8).
static const uint32_t* channelInit(Channel* ch, const uint32_t* rec)
{
	memset(ch, 0, sizeof(*ch));
	const uint32_t h = rec[0];
	ch->hdr = h;
	ch->id = (h & 0x10000000u) | ((h & 0xff00u) << 8) | 0x20000000u | (h & 0xff);
	ch->nInputs = (int)((h >> 16) & 0xff);
	if (!(h & 0x10000000u)) {
		const uint32_t up = rec[1] >> 16;
		ch->max = (int32_t)up;
		ch->base = -(int32_t)(int16_t)up;
		ch->min = ch->base - 10000;
		ch->outId = rec[2];
		ch->inMap = rec + 3;
	} else {
		ch->base = 0;
		ch->max = (int32_t)((rec[1] >> 16) & 0x7fff);
		ch->min = (int32_t)(rec[1] | 0xffff0000u);
		ch->inMap = rec + 2;
	}
	return ch->inMap + ch->nInputs;
}

// Builds a state's sub (section 3) or master (section 4) channels (CreateSubMixChannels
// 0x800B362C, CreateMixChannels 0x800B37D4).
static bool createChannels(MixState* s, int field, Channel** out, int* count)
{
	const uint32_t* sec = section(s, field);
	if (!sec) return true;
	if (field == 4) {
		// The master section's second word is how many output blocks there are.
		s->nGroups = (int32_t)sec[1];
		if (s->nGroups < 0 || s->nGroups > 64) return false;
		s->outBlock = calloc((size_t)(s->nGroups ? s->nGroups : 1) * 16, sizeof(int32_t));
		if (!s->outBlock) return false;
	}
	const int n = (int32_t)sec[0];
	if (n <= 0) return true;
	*out = calloc((size_t)n, sizeof(Channel));
	if (!*out) return false;
	const uint32_t* rec = sec + 4;
	for (int i = 0; i < n; i++) {
		if (!span(rec, 3)) return false;
		rec = channelInit(&(*out)[(*count)++], rec);
		if (!span(rec, 0)) return false;
	}
	return true;
}

// Builds one copy of a state from its block of the file. The inputs are connected later, once
// every state exists (NFSMixMap::CreateMainMapState 0x800B26E0).
static bool createState(int st, int copy)
{
	MixState* s = &s_map.st[st][copy];
	const int32_t* hdr = (const int32_t*)s_map.file;
	const int32_t tableOff = hdr[2];
	const int32_t* table = (const int32_t*)(s_map.file + tableOff);
	if (st >= hdr[1] || !span(table + st, 1) || table[st] == -1 ||
	    !span(s_map.file + table[st], 7)) {
		mixLog("%s: no state block", kStateName[st]);
		return false;
	}
	s->live = true;
	s->state = st;
	s->copy = copy;
	s->blk = s_map.file + table[st];
	const uint32_t* maps = section(s, 5);
	s->outMaps = maps ? maps : NULL;
	return createMixCtls(s) && create3DMixCtls(s) && createEvtMixCtls(s) &&
	       createChannels(s, 3, &s->sub, &s->nSub) &&
	       createChannels(s, 4, &s->master, &s->nMaster);
}

// Allocates a channel's input pointers, the 3D ones after the rest (SetNumFixedInputs
// 0x800B19AC).
static bool channelInputs(Channel* ch, int nFixed, int n3D)
{
	ch->n3D = n3D;
	ch->nFixed = nFixed;
	const int total = nFixed + n3D;
	ch->fixed = calloc((size_t)(total ? total : 1), sizeof(const int32_t*));
	if (!ch->fixed) return false;
	ch->in3D = n3D > 0 ? ch->fixed + nFixed : NULL;
	return true;
}

// Counts and allocates the sub channels' inputs. One from another state counts once per copy
// of that state (InitializeSubChannels 0x800B3918).
static bool initSubChannels(MixState* s)
{
	for (int i = 0; i < s->nSub; i++) {
		Channel* ch = &s->sub[i];
		int nFixed = 0, n3D = 0;
		for (int k = 0; k < ch->nInputs; k++) {
			const uint32_t id = ch->inMap[k];
			const uint32_t st = (id >> 16) & 0xff;
			if ((int)st == s->state) {
				if ((id & 0xe0000000u) == 0x80000000u) n3D++;
				else nFixed++;
			} else {
				nFixed += copiesOf(st);
			}
		}
		if (!channelInputs(ch, nFixed, n3D)) return false;
	}
	return true;
}

// Tells a 3D control's position controller how far the camera record in use reaches (the
// farthest of its four quadrants) and its flags (SetupMixConnections 0x800B5E54,
// ChangeCameraState 0x800B5ED4).
static void ctl3DTellPos(Ctl3D* c)
{
	uint32_t far = 0;
	for (int q = 2; q < 6; q++) {
		const uint32_t m = (c->cam[q] >> 16) & 0x7fff;
		if (far < m) far = m;
	}
	c->pos->out[POS3D_MAXDIST] = (int32_t)far;
	c->pos->out[POS3D_CAMFLAGS] = (int32_t)(c->cam[0] & 0xff00);
}

// Sets the master channels up: the block of output words each writes (one per sound, shared
// by the channels that feed it), its output map, its inputs, and the sound's slots, pointed
// at those words. A channel whose sound the port lacks gets no block and is never run
// (InitializeMasterChannels 0x800B3A7C).
static bool initMasterChannels(MixState* s)
{
	const uint32_t* outMap = s->outMaps;
	for (int i = 0; i < s->nMaster; i++) {
		Channel* ch = &s->master[i];
		// The block's index: how many times the sound changed, in channel order, before the
		// first channel that feeds this one's.
		bool found = false;
		int cnt = 0;
		uint32_t prev = 0;
		for (int j = 0; j < s->nMaster; j++) {
			const uint32_t o = s->master[j].outId;
			if ((o & 0xfffffff0u) == (ch->outId & 0xfffffff0u)) {
				if (!found) { ch->group = cnt; found = true; }
				if (o == ch->outId) break;
			} else if (prev != o) {
				cnt++;
			}
			prev = o;
		}
		if ((ch->hdr & 0xff000000u) == 0xc0000000u) {
			if (ch->group >= s->nGroups) {
				mixLog("%s master %d: group %d of %d", kStateName[s->state], i, ch->group, s->nGroups);
				return false;
			}
			ch->block = s->outBlock + ch->group * 16;
		}
		if (!outMap || !span(outMap, 1) || !span(outMap, 1 + (outMap[0] & 0xf))) return false;
		ch->outMap = outMap;
		outMap += 1 + (outMap[0] & 0xf);

		// The inputs.
		int nFixed = 0, n3D = 0;
		for (int k = 0; k < ch->nInputs; k++) {
			const uint32_t id = ch->inMap[k];
			const uint32_t st = (id >> 16) & 0xff;
			if ((id & 0xe0000000u) == 0x80000000u) n3D++;
			else if ((int)st == s->state) nFixed++;
			else nFixed += copiesOf(st);
		}
		if (!channelInputs(ch, nFixed, n3D)) return false;

		MixObj* sfx = objFind((ch->outId & 0xe0ffffffu) | ((uint32_t)s->copy << 11));
		if (!sfx) {
			ch->block = NULL;
			continue;
		}
		ch->sfx = sfx;
		// Connect the 3D ones, which come first in the list, and the controllers they read.
		const uint32_t* in = ch->inMap;
		if (ch->n3D > 0) {
			for (int k = 0; k < ch->n3D; ) {
				const uint32_t id = *in++ | ((uint32_t)s->copy << 11);
				Ctl3D* c = get3DMixCtl(s, id);
				if (!c) break;
				ch->in3D[k++] = c->out;
				// PORT: guard. Retail always has the controller; without one the control
				// stays idle.
				MixObj* pos = objFind((c->hdr & 0x1fffffffu) | 0x60000000u);
				if (pos) {
					c->pos = pos;
					ctl3DTellPos(c);
				}
			}
		}
		// Point the sound's slots at the words this channel writes.
		if (ch->block) {
			const uint32_t n = ch->outMap[0] & 0xf;
			for (uint32_t k = 1; k <= n; k++) {
				const uint32_t e = ch->outMap[k];
				sfx->slot[(e >> 16) & 0xf] = &ch->block[(e >> 24) & 0xf];
				sfx->f98 = ch->n3D == 0 ? ch->base : 0;
			}
		}
		ch->inMap = in;   // past the 3D inputs, for connectMixChannel
	}
	return true;
}

// ---------------------------------------------------------------- connection

// Connects a channel's next plain input; past its count, ignored (SetInputPtr 0x800B19E8).
static void setInput(Channel* ch, const int32_t* p)
{
	if (ch->connected >= ch->nFixed) return;
	ch->fixed[ch->connected++] = p ? p : s_zero;
}

// Connects a channel's plain inputs. The file lists master channels first, then sub
// channels, then MixCtls and envelopes in any order. One of another state is added once per
// copy of that state.
//
// As in retail, channels are always taken from copy 0, and so are this state's own MixCtls
// and envelopes, whichever copy is being connected (ConnectMixChannel 0x800B468C).
static void connectMixChannel(MixState* s, Channel* ch)
{
	const uint32_t* p = ch->inMap;
	uint32_t id = *p;
	uint32_t cls;
	for (;;) {
		p++;
		cls = id & 0xf0000000u;
		if (cls != 0x20000000u) break;
		const uint32_t st = (id >> 16) & 0xff;
		const Channel* m = stateMaster(id, 0);
		if ((int)st == s->state && (uint32_t)s_map.mapId == ((id >> 4) & 0xf0)) {
			setInput(ch, m ? &m->value : NULL);
		} else {
			for (int c = 0; c < copiesOf(st); c++) setInput(ch, m ? &m->value : NULL);
		}
		id = *p;
	}
	while (cls == 0x30000000u) {
		const uint32_t st = (id >> 16) & 0xff;
		const Channel* m = stateSub(id, 0);
		if ((int)st == s->state && (uint32_t)s_map.mapId == ((id >> 4) & 0xf0)) {
			setInput(ch, m ? &m->value : NULL);
		} else {
			for (int c = 0; c < copiesOf(st); c++) setInput(ch, m ? &m->value : NULL);
		}
		id = *p++;
		cls = id & 0xf0000000u;
	}
	for (;;) {
		if ((cls != 0 && cls != 0xb0000000u) || ch->connected >= ch->nFixed) return;
		const uint32_t st = (id >> 16) & 0xff;
		if (cls == 0xb0000000u) {
			if ((int)st == s->state) {
				const EvtCtl* e = stateEvt(id, 0);
				setInput(ch, e ? &e->out : NULL);
			} else {
				for (int c = 0; c < copiesOf(st); c++) {
					const EvtCtl* e = stateEvt(id, c);
					setInput(ch, e ? &e->out : NULL);
				}
			}
		} else {
			if ((int)st == s->state && (uint32_t)s_map.mapId == ((id >> 8) & 0xf)) {
				const MixCtl* m = stateMixCtl(id, 0);
				setInput(ch, m ? &m->out : NULL);
			} else {
				for (int c = 0; c < copiesOf(st); c++) {
					const MixCtl* m = stateMixCtl(id, c);
					setInput(ch, m ? &m->out : NULL);
				}
			}
		}
		id = *p++;
		cls = id & 0xf0000000u;
	}
}

// Where a scale or a trigger is read from: an object's output, a 3D control's dB, or the
// constant 1 (GetScaleOutputPtr 0x800B42D8).
static const int32_t* scalePtr(MixState* s, uint32_t id)
{
	switch (id & 0xe0000000u) {
	case 0x40000000u:
	case 0x60000000u:
		return &objRead((id & 0xe0ffffffu) | ((uint32_t)s->copy << 11))->out[id & 0xf];
	case 0x80000000u:
		for (int i = 0; i < s->n3D; i++)
			if (s->c3d[i].id == id) return s->c3d[i].out;
		break;
	default:
		break;
	}
	return &s_unity;
}

// Connects a data proc to what it reads: a MixCtl of this state, a channel, an object's
// output or a 3D control (ConnectDataProc 0x800B446C).
static void connectDataProc(MixState* s, DataProc* d)
{
	const uint32_t id = d->id;
	switch (id & 0xe0000000u) {
	case 0x00000000u:
		if ((int)(id & 0xff) < s->nCtl) d->in = &s->ctl[id & 0xff].out;
		break;
	case 0x20000000u: {
		const Channel* ch = (id & 0x10000u) ? stateSub(id, 0) : stateMaster(id, 0);
		if (ch) d->in = &ch->value;
		break;
	}
	case 0x40000000u:
	case 0x60000000u:
		d->in = &objRead((id & 0xe0ffffffu) | ((uint32_t)s->copy << 11))->out[id & 0xf];
		break;
	case 0x80000000u: {
		const Ctl3D* c = get3DMixCtl(s, id & 0xf00f00ffu);
		if (c) d->in = c->out;
		break;
	}
	default:
		break;
	}
	// PORT: guard. Retail always finds it.
	if (!d->in) {
		mixLog("%s: data proc %08x reads nothing", kStateName[s->state], (unsigned)id);
		d->in = s_zero;
	}
}

// Connects everything in one state (NFSMixMap::ConnectMapProcs 0x800B2A44).
static void connectState(MixState* s)
{
	for (int i = 0; i < s->nDp; i++) connectDataProc(s, &s->dp[i]);
	for (int i = 0; i < s->nCtl; i++) s->ctl[i].scale = scalePtr(s, s->ctl[i].scaleId);
	for (int i = 0; i < s->nEvt; i++) {
		EvtCtl* e = &s->evt[i];
		e->scale = scalePtr(s, e->rec[2]);
		e->trig = scalePtr(s, e->rec[3]);
	}
	for (int i = 0; i < s->nSub; i++)
		if (s->sub[i].nFixed > 0) connectMixChannel(s, &s->sub[i]);
	for (int i = 0; i < s->nMaster; i++) connectMixChannel(s, &s->master[i]);
	// PORT: guard. Report any input left unconnected and make it read 0. (A master without
	// a block never runs, so its inputs don't matter.)
	for (int pass = 0; pass < 2; pass++) {
		Channel* chs = pass ? s->master : s->sub;
		const int n = pass ? s->nMaster : s->nSub;
		for (int i = 0; i < n; i++) {
			Channel* ch = &chs[i];
			if (ch->connected < ch->nFixed && (!pass || ch->block))
				mixLog("%s %s %d: %d of %d inputs connected", kStateName[s->state],
				       pass ? "master" : "sub", i, ch->connected, ch->nFixed);
			for (int k = 0; k < ch->nFixed; k++)
				if (!ch->fixed[k]) ch->fixed[k] = s_zero;
		}
	}
}

// ---------------------------------------------------------------- updates

// Runs a data proc (UpdateMixDataProc 0x800B1DD4).
static void dataProcUpdate(DataProc* d)
{
	int32_t v = *d->in > 0 ? *d->in : 0;
	if (v > 0x7fff) v = 0x7fff;
	d->q15 = curveOut(d->curve, v, false);
	d->dB = dbFromQ15(d->q15);
}

// Runs a MixCtl: the data proc's level squeezed into the range, in dB, then scaled by a gain
// or a 3D control's attenuation (UpdateMixCtl 0x800B1CC8).
static void mixCtlUpdate(MixCtl* c)
{
	const int32_t o = dbFromQ15(0x7fff - (((0x7fff - c->dp->q15) * c->ratio) >> 15)) + c->offset;
	int32_t sc = *c->scale;
	if ((c->scaleId & 0xe0000000u) == 0x80000000u) sc = q15FromDb(sc);
	c->out = (o * sc) >> 15;
}

static const float kFrameMs = 0x1.0aaaaep+4f;   // a 60 Hz frame, ms (0x41855557)

static int32_t clampQ15(int32_t v)
{
	return v < 0 ? 0 : (v > 0x7fff ? 0x7fff : v);
}

// Sets the envelope from stage word `w`'s curve at x.
static void evtShape(EvtCtl* e, uint32_t w, int32_t x)
{
	const int32_t c = curveOut((int)((w >> 12) & 0xf), x, false);
	e->env = e->range < 0 ? c : 0x7fff - c;
}

// Envelope kind 0: attack, release, done (UpdateAREvent 0x800B65A0).
static void evtAR(EvtCtl* e)
{
	const uint32_t* r = e->rec;
	const float t = e->timer;
	const float A = (float)(r[4] & 0xfff) * kFrameMs, R = (float)(r[6] & 0xfff) * kFrameMs;
	if (A <= t) {
		if (R <= t - A) { e->env = 0x7fff; e->timer = 0.0f; return; }
		evtShape(e, r[6], clampQ15((int32_t)(32767.0f - ((t - A) * 32767.0f) / R)));
	} else {
		evtShape(e, r[4], (int32_t)((t * 32767.0f) / A));
	}
}

// Envelope kind 1: attack, hold for the sustain time, release (UpdateASREvent 0x800B6708).
static void evtASR(EvtCtl* e)
{
	const uint32_t* r = e->rec;
	const float t = e->timer;
	const float A = (float)(r[4] & 0xfff) * kFrameMs, S = (float)(r[5] & 0xfff) * kFrameMs,
	            R = (float)(r[6] & 0xfff) * kFrameMs;
	if (A <= t) {
		if (t - A <= S) { e->env = 0; return; }
		const float u = t - (A + S);
		if (R <= u) { e->env = 0x7fff; e->timer = 0.0f; return; }
		evtShape(e, r[6], clampQ15((int32_t)(32767.0f - (u * 32767.0f) / R)));
	} else {
		evtShape(e, r[4], (int32_t)((t * 32767.0f) / A));
	}
}

// Envelope kind 2: attack, hold for as long as the trigger is on, release. If the trigger
// becomes 1 again during the release, it attacks afresh from the level it had got down to
// (UpdateATREvent 0x800B68B4).
static void evtATR(EvtCtl* e)
{
	const uint32_t* r = e->rec;
	const float t = e->timer;
	const float A = (float)(r[4] & 0xfff) * kFrameMs, R = (float)(r[6] & 0xfff) * kFrameMs;
	if (A <= t) {
		if (*e->trig != 0) {
			if (*e->trig == 1 && e->mark != 0.0f) {
				e->mark = 0.0f;
				e->active = 1;
				e->start = e->out;
				e->env = 0x7fff;
				e->timer = 0.0f;
				return;
			}
			e->env = 0;
			e->mark = 0.0f;
			e->timer = A;
			e->active = 0;
			e->start = 0;
			return;
		}
		if (e->mark == 0.0f) e->mark = t;
		const float u = e->timer - e->mark;
		if (R < u) {
			e->start = 0;
			e->env = 0x7fff;
			e->mark = 0.0f;
			e->active = 0;
			e->timer = 0.0f;
			return;
		}
		evtShape(e, r[6], (int32_t)(32767.0f - (u * 32767.0f) / R));
	} else {
		// Let go during the attack: skip to the release, from the level reached.
		if (*e->trig == 0) {
			e->env = 0;
			e->active = 1;
			e->start = e->out;
			e->timer = A;
			return;
		}
		evtShape(e, r[4], (int32_t)((t * 32767.0f) / A));
	}
}

// Runs an envelope and works out its level: the range by how far on it is, scaled
// (UpdateEvtMixCtl 0x800B6AB8).
static void evtUpdate(EvtCtl* e, float dt)
{
	if (e->timer == 0.0f && *e->trig == 0) {
		e->active = 0;
		e->mark = 0.0f;
		e->out = 0;
		return;
	}
	e->timer = (float)((double)dt * 1000.0 + (double)e->timer);
	switch ((e->rec[0] >> 24) & 0xf) {
	case 0: evtAR(e); break;
	case 1: evtASR(e); break;
	case 2: evtATR(e); break;
	default: e->out = 0; break;
	}
	const float k = (32767.0f - (float)e->env) * (1.0f / 32768.0f);
	int32_t o;
	if (!e->active) o = (int32_t)(k * (float)e->range);
	else if (*e->trig == 0) o = (int32_t)(k * (float)e->start);
	else o = (int32_t)(k * (float)(e->range - e->start)) + e->start;
	e->out = (int32_t)((float)*e->scale / 32767.0f * (float)o);
}

// Switches a 3D control to its record for camera state `cam`, or its first if it has none
// (ChangeCameraState 0x800B5ED4).
static void ctl3DChangeCamera(Ctl3D* c, int cam)
{
	const int ncam = (int)((c->hdr >> 24) & 0xf);
	c->cam = c->rec + 1;
	for (int i = 0; i < ncam; i++) {
		const uint32_t* r = c->rec + 1 + i * 6;
		if ((int)((r[0] >> 24) & 0xf) == cam) { c->cam = r; break; }
	}
	ctl3DTellPos(c);
}

// Runs a 3D control: attenuation and azimuth from where its object is (Update3DMixCtl
// 0x800B5FCC).
//
// A camera record's word 0 says whether to go by the camera or the car, for the distance
// (bits 12..15) and the angle (8..11), 0 being the camera. Words 2..5 are the four
// quadrants' distance ranges, the near end in the low half and the far one in the high;
// word 1 has their curves in nibbles 7, 4, 6 and 5. The attenuation blends the angle's
// quadrant with the next one. Out of reach of both it is silent.
static void ctl3DUpdate(Ctl3D* c)
{
	MixObj* o = c->pos;
	if (s_cam.valid && o->out[POS3D_CAMERA] == 0 && s_cam.cur != s_cam.prev)
		ctl3DChangeCamera(c, s_cam.cur);
	const uint32_t w0 = c->cam[0], w1 = c->cam[1];
	const uint32_t distSel = (w0 >> 12) & 0xf, azSel = (w0 >> 8) & 0xf;
	float dist = -1.0f;
	if (distSel == 0) dist = (float)o->out[1];
	else if (distSel == 1) dist = (float)o->out[0];
	if (azSel == 0) c->out[1] = o->out[3];
	else if (azSel == 1) c->out[1] = o->out[2];
	const uint32_t az = (uint32_t)c->out[1];
	// The angle's quadrant A and the next one round, B.
	static const uint8_t kA[4] = { 2, 3, 4, 5 }, kB[4] = { 3, 4, 5, 2 };
	static const uint8_t kShiftA[4] = { 28, 16, 24, 20 }, kShiftB[4] = { 16, 24, 20, 28 };
	const uint32_t q = (az >> 14) & 3;
	const uint32_t A = c->cam[kA[q]], B = c->cam[kB[q]];
	const int cA = (int)((w1 >> kShiftA[q]) & 0xf), cB = (int)((w1 >> kShiftB[q]) & 0xf);
	const int32_t azq = (int32_t)(az - q * 0x4000);
	const float minA = (float)(A & 0x7fff), maxA = (float)((A >> 16) & 0x7fff);
	const float minB = (float)(B & 0x7fff), maxB = (float)((B >> 16) & 0x7fff);
	if (dist <= maxA || dist <= maxB) {
		float la = dist < minA ? minA : dist;
		float lb = dist < minB ? minB : dist;
		if (maxA < la) la = maxA;
		if (maxB < lb) lb = maxB;
		// PORT: guard. An empty range would divide 0 by 0.
		const int32_t x[2] = {
			maxA > minA ? (int32_t)((la - minA) / (maxA - minA) * 32767.0f) : 0,
			maxB > minB ? (int32_t)((lb - minB) / (maxB - minB) * 32767.0f) : 0,
		};
		c->shaped = azimShape(cA, cB, x, azq);
		c->out[0] = c->shaped;
	} else {
		c->out[0] = -10000;
	}
}

// Runs a channel: the base plus every plain input, clamped (NFSMixChannel::ProcessMix
// 0x800B1B20).
static void channelMix(Channel* ch)
{
	int32_t v = ch->base;
	for (int k = 0; k < ch->nFixed; k++) v += *ch->fixed[k];
	if (v > ch->max) v = ch->max;
	if (v < ch->min) v = ch->min;
	ch->value = v;
}

// Runs a master channel and writes its output words. Each is the channel's level plus a 3D
// control's attenuation and the output map entry's own offset, as Q15, with the control's
// azimuth in the upper half (NFSMasterMixChannel::ProcessMix 0x800B1A28).
static void masterMix(Channel* ch)
{
	static const int32_t kNoAzim = 0;
	if (!ch->block) return;
	channelMix(ch);
	const uint32_t n = ch->outMap[0] & 0xf;
	for (uint32_t k = 1; k <= n; k++) {
		const uint32_t e = ch->outMap[k];
		int32_t* dest = &ch->block[(e >> 24) & 0xf];
		const int32_t* az = &kNoAzim;
		int32_t v;
		if (ch->n3D < 1) {
			v = (int16_t)(e & 0xffff) + ch->value;
		} else {
			const uint32_t i = (e >> 20) & 0xf;
			// PORT: guard, past the 3D inputs or one that could not be connected.
			const int32_t* p = (int)i < ch->n3D && ch->in3D[i] ? ch->in3D[i] : s_zero;
			az = p + 1;
			v = p[0] + (int16_t)(e & 0xffff) + ch->value;
		}
		const uint32_t q = v < -10000 ? 0 : (v < 1 ? (uint32_t)q15FromDb(v) : 0x7fff);
		*dest = (int32_t)(q | ((uint32_t)*az << 16));
	}
}

// Runs one copy of a state for a frame, inputs before what reads them
// (NFSMixMapProc::UpdateState 0x800B51E8).
static void updateState(MixState* s, float dt)
{
	for (int i = 0; i < s->nDp; i++) dataProcUpdate(&s->dp[i]);
	for (int i = 0; i < s->nCtl; i++) mixCtlUpdate(&s->ctl[i]);
	for (int i = 0; i < s->nEvt; i++) evtUpdate(&s->evt[i], dt);
	// PORT: a control with no position controller stays silent.
	for (int i = 0; i < s->n3D; i++)
		if (s->c3d[i].pos) ctl3DUpdate(&s->c3d[i]);
	for (int i = 0; i < s->nSub; i++) channelMix(&s->sub[i]);
	for (int i = 0; i < s->nMaster; i++) masterMix(&s->master[i]);
}

// ---------------------------------------------------------------- controllers

// The controllers this file runs itself, before the map. `v` in these is busVolumes'.
// See mixmapMasterVolume.
static int32_t masterVolume(const float v[7], int ch)
{
	static const int8_t kField[7] = { -1, 1, 3, 2, 4, 5, 6 };
	if (ch < 1 || ch > 6) return 0x7fff;
	return (int32_t)(v[0] * v[kField[ch]] * 32767.0f);
}

// The seven volume sliders, 0..1, from the mixer buses the audio options are applied to.
static void busVolumes(float v[7])
{
	v[0] = audioGetBusVolume(AUDIO_BUS_MASTER);
	v[1] = audioGetBusVolume(AUDIO_BUS_SPEECH);
	v[2] = audioGetBusVolume(AUDIO_BUS_FE_MUSIC);
	v[3] = audioGetBusVolume(AUDIO_BUS_IG_MUSIC);
	v[4] = audioGetBusVolume(AUDIO_BUS_SFX);
	v[5] = audioGetBusVolume(AUDIO_BUS_ENGINE);
	v[6] = audioGetBusVolume(AUDIO_BUS_TIRE);
}

// MasterVol's outputs: 0..5 how far down each slider is, 6 the pause, 8..13 the sliders times
// the master's, Q15. PORT: left out are 7 (set in one mode's races from state the port lacks),
// 15 (certain movies playing) and 14's drag / drift case (SFXCTL_MasterVol::UpdateParams
// 0x80096CA0).
static void masterVolUpdate(MixObj* o, const float v[7], bool paused)
{
	const float c = (float)curveOut(1, (int32_t)(v[0] * 32767.0f), false) / 32767.0f;
	static const int8_t kSlider[6] = { 2, 3, 1, 4, 6, 5 };
	for (int i = 0; i < 6; i++)
		o->out[i] = (int32_t)((1.0f - v[0] * v[kSlider[i]] * c) * 32767.0f);
	o->out[6] = paused ? 1 : 0;
	o->out[7] = 0;
	static const int8_t kGmv[6] = { 3, 2, 1, 4, 6, 5 };
	for (int i = 0; i < 6; i++) o->out[8 + i] = masterVolume(v, kGmv[i]);
	o->out[14] = o->out[1];
	o->out[15] = 0;
}

// Shifting's outputs: the sliders times the master's, and the in-game music's scale. PORT:
// that scale (g_IG_Music_Scale) ducks the music for something not identified yet, so it
// stays at full (SFXCTL_Shifting::UpdateMixerOutputs 0x8008FE78).
static void shiftingObjUpdate(MixObj* o, const float v[7])
{
	const int32_t musicScale = 0x7fff;
	o->out[0] = masterVolume(v, 1);
	o->out[1] = masterVolume(v, 3);
	o->out[2] = musicScale;
	o->out[3] = masterVolume(v, 4);
	o->out[4] = masterVolume(v, 5);
	o->out[5] = masterVolume(v, 6);
	int32_t d = 0x7fff - musicScale;
	o->out[6] = d < 0 ? 0 : (d > 0x7fff ? 0x7fff : d);
}

// Speech's output 1 is on while a line plays, which is what ducks the rest. PORT: for one
// value of an unidentified speech global (0x803DBB48 == 3) retail sets output 0 instead
// (SFXObj_Speech::UpdateParams 0x800A3668).
static void speechObjUpdate(MixObj* o)
{
	if (!speechIsPlaying()) {
		o->out[0] = 0;
		o->out[1] = 0;
	} else {
		o->out[1] = 1;
	}
}

// Normalises a 2D vector; a zero one gives (1, 0) (bNormalize 0x8005D0F4).
static void norm2(float out[2], float x, float y)
{
	const float sq = x * x + y * y;
	const float len = sq > 5e-11f ? sqrtf(sq) : 0.0f;
	if (len == 0.0f) { out[0] = 1.0f; out[1] = 0.0f; return; }
	out[0] = x / len;
	out[1] = y / len;
}

// Moves the listener to the camera and picks the camera state, which the 3D controls' records
// go by: 0 a chase view, 1 bumper, 2 hood, 3 the crash and jump cameras (zones 6 and 7).
// PORT: retail's state 4, for an NIS, is left out (SndCamera::UpdateCameras 0x8008DB18).
static void sndCameraUpdate(const MixMapIn* in)
{
	norm2(s_cam.normCamDir, in->camLook[0] - in->camEye[0], in->camLook[1] - in->camEye[1]);
	s_cam.avgCamDir[0] = s_cam.normCamDir[0];
	s_cam.avgCamDir[1] = s_cam.normCamDir[1];
	s_cam.worldCamPos[0] = in->camEye[0];
	s_cam.worldCamPos[1] = in->camEye[1];
	s_cam.worldCarPos[0] = in->carPos[0];
	s_cam.worldCarPos[1] = in->carPos[1];
	norm2(s_cam.normCarDir, in->carFwd[0], in->carFwd[1]);
	s_cam.carPos[0] = in->carPos[0];
	s_cam.carPos[1] = in->carPos[1];
	s_cam.prev = s_cam.cur;
	if (in->zone == 6 || in->zone == 7)
		s_cam.cur = 3;
	else
		s_cam.cur = in->povType == CARDB_POV_BUMPER ? 1 : (in->povType == CARDB_POV_HOOD ? 2 : 0);
	s_cam.valid = true;
}

// The angle of `obj` off `dir` as seen from `pos`, 0x10000 a full turn: 0 is dead ahead, the
// left half is above 0x8000 (SetCameraAngle 0x800973F4).
static int32_t cameraAngle(const float obj[2], const float dir[2], const float pos[2])
{
	float d[2];
	norm2(d, obj[0] - pos[0], obj[1] - pos[1]);
	uint16_t a = (uint16_t)(0x4000 - bASin(d[0] * dir[0] + d[1] * dir[1]));
	if (-d[1] * dir[0] + d[0] * dir[1] < 0.0f) a = (uint16_t)~a;
	return a;
}

// The distance between two points, whole metres.
static int32_t dist2(const float a[2], const float b[2])
{
	const float dx = a[0] - b[0], dy = a[1] - b[1];
	const float sq = dx * dx + dy * dy;
	return sq > 5e-11f ? (int32_t)sqrtf(sq) : 0;
}

// The last mixmapUpdate's dt and pause, for the Doppler.
static float s_objDt;
static bool  s_objPaused;
// Debug: the lowest and highest Doppler mean of the opponents and traffic since the last
// report, and whose they were.
static float s_dopLo = 1.0f, s_dopHi = 1.0f;
static int   s_dopLoObj = -1, s_dopHiObj = -1;

// Works out a 3D position's pitch factor from how fast its distance changes, with sound at
// 343 m/s, and keeps the mean of the last four. The player's own car goes by its distance
// from the camera, everything else by its distance from the player's car
// (UpdateDoppler 0x80097B74).
static void dopplerUpdate(MixObj* o)
{
	if (s_objPaused || !(s_objDt > 0.0f)) return;
	o->dopCur = (float)(o == &s_obj[OBJ_3DCARPOS] ? o->out[1] : o->out[0]);
	float f = 1.0f;
	if (o->dopCur >= 0.0f && o->dopPrev >= 0.0f)
		f = 343.0f / ((o->dopCur - o->dopPrev) / s_objDt + 343.0f);
	o->dopHist[o->dopI] = f;
	o->dopI = (uint8_t)((o->dopI + 1) % 4);
	if (o->dopN < 4) o->dopN++;
	float sum = 0.0f;
	for (int i = 0; i < o->dopN; i++) sum += o->dopHist[i];
	o->dopAvg = sum / (float)o->dopN;
	o->dopPrev = o->dopCur;
	const int k = (int)(o - s_obj);
	if ((k >= OBJ_AI3DCARPOS && k < OBJ_AI3DCARPOS + MIXMAP_AI_COPIES) ||
	    (k >= OBJ_3DTRAFFICPOS && k < OBJ_3DTRAFFICPOS + MIXMAP_TRAFFIC_COPIES)) {
		if (o->dopAvg < s_dopLo) { s_dopLo = o->dopAvg; s_dopLoObj = k; }
		if (o->dopAvg > s_dopHi) { s_dopHi = o->dopAvg; s_dopHiObj = k; }
	}
}

// Forgets a 3D position's Doppler history.
static void dopplerReset(MixObj* o)
{
	o->dopCur = o->dopPrev = -1.0f;
	memset(o->dopHist, 0, sizeof(o->dopHist));
	o->dopN = o->dopI = 0;
	o->dopAvg = 0.0f;
}

// Fills in a 3D position's outputs: 0 and 2 its distance and angle from the car, 1 and 3 from
// the camera. Detached, they keep their values (SFXCTL_3DObjPos::UpdateParams 0x80097B10,
// GenerateSinglePlayerMix 0x800974B4).
static void objPosUpdate(MixObj* o, const float pos[2])
{
	if (o->noPos) return;
	o->out[3] = cameraAngle(pos, s_cam.avgCamDir, s_cam.worldCamPos);
	o->out[1] = dist2(pos, s_cam.worldCamPos);
	o->out[2] = cameraAngle(pos, s_cam.normCarDir, s_cam.worldCarPos);
	o->out[0] = dist2(pos, s_cam.worldCarPos);
	dopplerUpdate(o);
}

// ---------------------------------------------------------------- public

bool mixmapReady(void) { return s_map.ready; }

void mixmapShutdown(void)
{
	for (int k = 0; k < MIX_STATES * MIX_COPIES; k++) {
		MixState* s = &s_map.st[k / MIX_COPIES][k % MIX_COPIES];
		for (int i = 0; i < s->nSub; i++) free(s->sub[i].fixed);
		for (int i = 0; i < s->nMaster; i++) free(s->master[i].fixed);
		free(s->dp);
		free(s->ctl);
		free(s->evt);
		free(s->c3d);
		free(s->sub);
		free(s->master);
		free(s->outBlock);
	}
	free(s_map.file);
	memset(&s_map, 0, sizeof(s_map));
	memset(&s_cam, 0, sizeof(s_cam));
	for (int i = 0; i < OBJ_COUNT; i++) {
		memset(s_obj[i].out, 0, sizeof(s_obj[i].out));
		memset(s_obj[i].slot, 0, sizeof(s_obj[i].slot));
		s_obj[i].f98 = 0;
		s_obj[i].pos[0] = s_obj[i].pos[1] = 0.0f;
		dopplerReset(&s_obj[i]);
		// The fountains, planes and trains have no position until envsfx.c attaches one.
		s_obj[i].noPos = (i >= OBJ_3DFOUNTAINPOS && i < OBJ_PLANE) ||
			(i >= OBJ_3DPLANEPOS && i < OBJ_TRAIN) || (i >= OBJ_3DTRAINPOS && i < OBJ_FRONTEND);
	}
}

// Reads the file, builds every copy of every state, then connects them, which has to wait
// until they all exist (NFSMixMaster::InitMixMap 0x800B57A4). Copies nothing uses stay at
// rest and don't affect the others.
bool mixmapInit(const char* mxbPath)
{
	mixmapShutdown();
	FILE* f = fopen(mxbPath, "rb");
	if (!f) {
		mixLog("no %s -- the car's sounds keep full volume (copy SOUND/MIXMAPS)", mxbPath);
		return false;
	}
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	// Four spare zero words, as connectMixChannel reads one word past a channel's last input.
	s_map.file = n >= 0x20 && n < (1 << 20) ? calloc((size_t)n + 16, 1) : NULL;
	const bool read = s_map.file && fread(s_map.file, 1, (size_t)n, f) == (size_t)n;
	fclose(f);
	if (!read) {
		mixLog("%s: unreadable", mxbPath);
		mixmapShutdown();
		return false;
	}
	s_map.size = (uint32_t)n;
	const int32_t* hdr = (const int32_t*)s_map.file;
	s_map.mapId = hdr[0];
	if (hdr[1] < 2 || hdr[1] > MIX_STATES || !span(s_map.file + hdr[2], (uint32_t)hdr[1])) {
		mixLog("%s: %d states, table at %#x -- not a mix map", mxbPath, (int)hdr[1], (unsigned)hdr[2]);
		mixmapShutdown();
		return false;
	}
	// PORT: retail makes as many traffic copies as the race has drivers, and the fountains
	// only on some tracks; the port always makes them all.
	s_map.copies[0] = 1;   // Main
	s_map.copies[1] = 1;   // PlayerCar
	s_map.copies[2] = MIXMAP_AI_COPIES;
	s_map.copies[3] = MIXMAP_TRAFFIC_COPIES;
	s_map.copies[5] = MIXMAP_COL_COPIES;
	s_map.copies[6] = MIXMAP_DRIVEBY_COPIES;
	s_map.copies[4] = MIXMAP_FOUNTAIN_COPIES;
	s_map.copies[7] = MIXMAP_PLANE_COPIES;
	s_map.copies[8] = MIXMAP_TRAIN_COPIES;
	bool ok = true;
	for (int st = 0; ok && st < MIX_STATES; st++)
		for (int c = 0; ok && c < s_map.copies[st]; c++) ok = createState(st, c);
	for (int k = 0; ok && k < MIX_STATES * MIX_COPIES; k++) {
		MixState* s = &s_map.st[k / MIX_COPIES][k % MIX_COPIES];
		if (s->live) ok = initSubChannels(s) && initMasterChannels(s);
	}
	if (!ok) {
		mixLog("%s: malformed -- the car's sounds keep full volume", mxbPath);
		mixmapShutdown();
		return false;
	}
	for (int k = 0; k < MIX_STATES * MIX_COPIES; k++) {
		MixState* s = &s_map.st[k / MIX_COPIES][k % MIX_COPIES];
		if (s->live) connectState(s);
	}
	s_map.ready = true;
	// Log what was built.
	for (int st = 0; st < MIX_STATES; st++) {
		const MixState* s = &s_map.st[st][0];
		if (!s->live) continue;
		if (s_map.copies[st] > 1) mixLog("%s: %d copies", kStateName[st], s_map.copies[st]);
		int run = 0;
		for (int i = 0; i < s->nMaster; i++) run += s->master[i].block != NULL;
		mixLog("%s: %d MixCtls, %d 3D, %d envelopes, %d subs, %d masters (%d with a ported SFX)",
		       kStateName[st], s->nCtl, s->n3D, s->nEvt, s->nSub, s->nMaster, run);
		for (int i = 0; i < s->nMaster; i++) {
			const Channel* ch = &s->master[i];
			if (ch->block)
				mixLog("  master %d -> %s (%08x): %d inputs, %d 3D, base %d", i, ch->sfx->name,
				       (unsigned)ch->outId, ch->nFixed, ch->n3D, (int)ch->base);
		}
	}
	return true;
}

// The listener and this file's controllers first, then every state in order
// (EAXSound::Update 0x8007BDFC, NFSMixMap::ProcessMixMap).
void mixmapUpdate(const MixMapIn* in, float dt)
{
	if (!s_map.ready) return;
	s_objDt = dt;
	s_objPaused = in->paused;
	sndCameraUpdate(in);
	float v[7];
	busVolumes(v);
	masterVolUpdate(&s_obj[OBJ_MASTERVOL], v, in->paused);
	shiftingObjUpdate(&s_obj[OBJ_SHIFTING], v);
	speechObjUpdate(&s_obj[OBJ_SPEECH]);
	// The 3D positions, where carsfx.c, colsfx.c and envsfx.c last put them
	// (mixmapSetObjPos). First the player's car, the tunnel mouth and the wheels.
	objPosUpdate(&s_obj[OBJ_3DCARPOS], s_cam.carPos);
	objPosUpdate(&s_obj[OBJ_3DTUNNELPOS], s_obj[OBJ_3DTUNNELPOS].pos);
	objPosUpdate(&s_obj[OBJ_RWHEELPOS], s_obj[OBJ_RWHEELPOS].pos);
	objPosUpdate(&s_obj[OBJ_LWHEELPOS], s_obj[OBJ_LWHEELPOS].pos);
	// The opponents.
	for (int c = 0; c < MIXMAP_AI_COPIES; c++)
		objPosUpdate(&s_obj[OBJ_AI3DCARPOS + c], s_obj[OBJ_AI3DCARPOS + c].pos);
	// The collisions' impacts and scrapes.
	for (int c = 0; c < MIXMAP_COL_COPIES; c++) {
		objPosUpdate(&s_obj[OBJ_3DCOLPOS + c], s_obj[OBJ_3DCOLPOS + c].pos);
		objPosUpdate(&s_obj[OBJ_3DSCRAPEPOS + c], s_obj[OBJ_3DSCRAPEPOS + c].pos);
	}
	// The wooshes' lamp posts and passing cars.
	for (int c = 0; c < MIXMAP_DRIVEBY_COPIES; c++)
		objPosUpdate(&s_obj[OBJ_3DWOOSHPOS + c], s_obj[OBJ_3DWOOSHPOS + c].pos);
	// The traffic.
	for (int c = 0; c < MIXMAP_TRAFFIC_COPIES; c++)
		objPosUpdate(&s_obj[OBJ_3DTRAFFICPOS + c], s_obj[OBJ_3DTRAFFICPOS + c].pos);
	// The fountains, planes and trains.
	for (int c = 0; c < MIXMAP_FOUNTAIN_COPIES; c++)
		objPosUpdate(&s_obj[OBJ_3DFOUNTAINPOS + c], s_obj[OBJ_3DFOUNTAINPOS + c].pos);
	for (int c = 0; c < MIXMAP_PLANE_COPIES; c++)
		objPosUpdate(&s_obj[OBJ_3DPLANEPOS + c], s_obj[OBJ_3DPLANEPOS + c].pos);
	for (int c = 0; c < MIXMAP_TRAIN_COPIES; c++)
		objPosUpdate(&s_obj[OBJ_3DTRAINPOS + c], s_obj[OBJ_3DTRAINPOS + c].pos);
	// Then the map itself.
	for (int k = 0; k < MIX_STATES * MIX_COPIES; k++) {
		MixState* s = &s_map.st[k / MIX_COPIES][k % MIX_COPIES];
		if (s->live) updateState(s, dt);
	}
	if (s_cam.cur != s_cam.prev)
		mixLog("camera state %d -> %d", s_cam.prev, s_cam.cur);
	// Debug: every 5 s, the nitrous channel, the Doppler extremes and the music's levels.
	if ((s_map.reportIn -= dt) <= 0.0f) {
		s_map.reportIn = 5.0f;
		const MixObj* pos = &s_obj[OBJ_3DCARPOS];
		const MixState* car = &s_map.st[1][0];
		const Channel* m = car->nMaster > 4 ? &car->master[4] : NULL;
		const int32_t* p3 = m && m->n3D > 0 && m->in3D[0] ? m->in3D[0] : s_zero;
		mixLog("nitrous: master %d dB/100, 3D %d az %04x; slots %04x/%04x %04x/%04x; "
		       "car %d m %04x, camera %d m %04x; pause %d",
		       m ? (int)m->value : 0, (int)p3[0], (unsigned)(p3[1] & 0xffff),
		       (unsigned)mixmapQ15(MIXMAP_SFX_NITROUS, 0), (unsigned)mixmapAzim(MIXMAP_SFX_NITROUS, 0),
		       (unsigned)mixmapQ15(MIXMAP_SFX_NITROUS, 1), (unsigned)mixmapAzim(MIXMAP_SFX_NITROUS, 1),
		       (int)pos->out[0], (unsigned)pos->out[2], (int)pos->out[1], (unsigned)pos->out[3],
		       (int)s_obj[OBJ_MASTERVOL].out[6]);
		if (s_dopLoObj >= 0 || s_dopHiObj >= 0) {
			mixLog("doppler: lowest %.3f (%s), highest %.3f (%s) in the last 5 s",
			       (double)s_dopLo, s_dopLoObj >= 0 ? s_obj[s_dopLoObj].name : "-",
			       (double)s_dopHi, s_dopHiObj >= 0 ? s_obj[s_dopHiObj].name : "-");
			s_dopLo = s_dopHi = 1.0f;
			s_dopLoObj = s_dopHiObj = -1;
		}
		mixLog("music: slots %04x / %04x, speech %d",
		       (unsigned)mixmapQ15(MIXMAP_SFX_MUSIC, 0), (unsigned)mixmapQ15(MIXMAP_SFX_MUSIC, 1),
		       (int)s_obj[OBJ_SPEECH].out[1]);
	}
}

// The readers of a sound's output words, volume in the lower half, azimuth in the upper.
int32_t mixmapQ15(uint32_t sfxId, int slot)
{
	if (!s_map.ready) return 0x7fff;
	const MixObj* o = objFind(sfxId);
	if (!o || slot < 0 || slot > 15 || !o->slot[slot]) return 0;
	return *o->slot[slot] & 0x7fff;
}

int32_t mixmapAzim(uint32_t sfxId, int slot)
{
	if (!s_map.ready) return 0;
	const MixObj* o = objFind(sfxId);
	if (!o || slot < 0 || slot > 15 || !o->slot[slot]) return 0;
	return (int32_t)((uint32_t)*o->slot[slot] >> 16);
}

// Moves the mean pitch factor toward 1 by the kind of sound's strength. The strengths are
// g_DOPPLER_PARAMS (0x800BE3B4), in the order of MIXMAP_DOPPLER_*.
float mixmapDoppler(uint32_t ctlId, int which)
{
	static const float kParams[6] = { 0.35f, 0.33f, 0.6f, 0.3f, 0.3f, 0.3f };
	if (!s_map.ready) return 1.0f;
	const MixObj* o = objFind(ctlId);
	if (!o || which < 0 || which > 5) return 1.0f;
	if (s_objPaused) return 0.0f;
	const float f = (o->dopAvg - 1.0f) * kParams[which] + 1.0f;
	return fminf(fmaxf(f, 0.8f), 1.2f);
}

int32_t* mixmapObjOut(uint32_t id)
{
	MixObj* o = objFind(id);
	return o ? o->out : NULL;
}

void mixmapSetObjPos(uint32_t id, const float pos[3])
{
	MixObj* o = objFind(id);
	if (!o) return;
	o->noPos = !pos;
	if (!pos) return;
	o->pos[0] = pos[0];
	o->pos[1] = pos[1];
}

int32_t mixmapMasterVolume(int ch)
{
	float v[7];
	busVolumes(v);
	return masterVolume(v, ch);
}

int32_t mixmapCurveOut(int t, int32_t x, bool dB) { return curveOut(t, x, dB); }
int32_t mixmapQ15FromDb(int32_t x) { return q15FromDb(x); }
