// The world's ambient sounds: the jets over the city, the elevated trains and the
// fountains. Retail's CSTATEMGR_Planes, _Trains and _Enviro (Speed.elf 0x800AAD5C..;
// the whole spec is in tools/re/wip509/NOTES.md).
//
// Each kind has a table of things that can sound (a plane or a train is an entity of a
// world animation, a fountain a fixed point) and a few slots, one per mix map copy
// (MIXMAP_PLANE_COPIES etc.). A slot goes to an entry the car is near (planes 2000 m,
// trains 400 m, fountains 150 m), if need be taken from one farther away, and is freed
// when the car leaves or the animation is waiting to restart.
//
// The sounds are ENV_STATIC instances from ENV_COMMON_MB, which carsfx.c loads: sample
// 0 a train, 1 a plane, 4 a fountain. A URL race's planes play FX_MAIN_MEM from a bank
// loaded here.
#pragma once

#include <stdbool.h>

#include "worldanim.h"

// The race as the ambient sounds see it: the track (free roam is 4000) and its kind. A
// LAN Outrun on a URL track keeps the normal plane sound.
typedef struct {
	int  track;
	bool drag, url, lanOutrun;
} EnvSfxWorld;

// Loads the URL races' plane bank, if `url`, on mixer bus `bus`. carsfxSetup calls it,
// after making the mix map.
void envsfxSetup(const char* audioDir, int bus, bool url);
// Stops everything and unloads that bank; the next envsfxPreMix starts afresh.
// carsfxShutdown calls it.
void envsfxShutdown(void);

// Call before mixmapUpdate. Starts over if `w` or `anims` changed, hands the slots out
// round `carPos` (the player's car) and moves the sounds along with the animations.
void envsfxPreMix(const EnvSfxWorld* w, const WorldAnims* anims, const float carPos[3],
	float dt);
// Call after it. Sends each sound its level, pitch and azimuth from the map's outputs.
void envsfxUpdate(void);
