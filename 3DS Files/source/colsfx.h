// The collision sounds: impacts and scrapes for cars, walls and props, fed by
// the physics' impulses. Ported from retail's EAXCollision, its stSoundCollision
// objects and the stitch player their impacts go through.
//
// An impulse between two bodies opens a collision, which lives 0.3 s past its
// last impulse. Within 100 m of the player its first impulse sizes an impact and
// queues it; at most eight play at once, the player's and the nearest first. An
// impact is a "stitch": a few AEMS samples from MB_Stich_Collision, picked by the
// surface and the impact's strength from GLOBAL/InGameCommon.bun's table. (Retail
// spells it "stich"; its names are kept.) A collision sliding along also plays
// FX_Scrape at the slip's level, faded out when the collision ends.
//
// Each playing collision holds one of the mix map's five Collision state copies,
// whose SFXObj_Collision gives the impact and the scrape their volume and
// azimuth (mixmap.h).
//
// Where retail does it (Speed.elf):
//
//   EAXCollision       ctor 0x800800B8, Update 0x800807E4,
//                      CreatCollisionSample 0x800809C0,
//                      StartCollisionSample 0x80080B1C,
//                      ReleaseCollisionSample 0x80080C54, PlayScrape 0x8008090C,
//                      QueueImpactCollision 0x8008035C,
//                      UpdateQueueImpact 0x80080404
//   stSoundCollision   Initialize 0x80081070, Update 0x8008129C,
//                      SetUpCollisionEnding 0x80081000, BeginImpact 0x80081E1C,
//                      EndImpact 0x80081D80, BeginScrape 0x80081B84,
//                      EndScrape 0x80081DD4, UpdateScrapeParams 0x800818F8,
//                      UpdateCollisionEnding 0x800813B4,
//                      GenImpactIntensity 0x80081A30,
//                      GenScrapeIntensity 0x80081B14,
//                      CSISBeginScrape 0x80081494, CSISUpdateScrape 0x80081624
//   stWorldCollision   GetSurfaceType 0x80083D3C, GenImpactIntensity 0x80083F38,
//                      GenStichData 0x80083FEC, ShouldBeginImpact 0x800843DC
//   stCarOnCarCollision GetSurfaceType 0x8008383C, GenStichData 0x80083AFC,
//                      Initialize 0x80083CE8
//   cStichWrapper      Play 0x8008BC80, Update 0x8008BDFC
//   cSampleWarpper     Play 0x8008C344, Update 0x8008C11C, Destroy 0x8008C03C
//   LoaderSoundStichs  0x8008C7B4 (the 0x8003B500 chunks)
//   SFXObj_Collision   UpdateParams 0x800A27F8, ProcessUpdate 0x800A298C,
//                      NewAttachment 0x800A2B44
#pragma once

#include "carsim.h"

#include <stdbool.h>
#include <stdint.h>

// Loads the stitches from `bunPath` (GLOBAL/InGameCommon.bun) and the banks from
// `audioDir` (audio/, with its trailing slash), and hooks carsim's impulses.
// Call it once the mix map is up (carsfxSetup loads it), or the sounds go on the
// plain effects bus. `player` is the human player's car; `rng` the random state
// to share, NULL for its own. A missing piece leaves the collisions silent,
// nothing else.
void colsfxSetup(const char* audioDir, const char* bunPath, const CarSim* player,
	uint32_t* rng);
// Before mixmapUpdate each frame: ages the collisions and feeds the mix map.
// `paused`: the pause menu is up.
void colsfxPreMix(bool paused, float dt);
// After mixmapUpdate: takes the mix map's levels and runs the sounds.
void colsfxUpdate(float dt);
// The photo shoot's camera click, made at the next colsfxPreMix
// (EAXSound::PlayCameraSnapShot 0x8007D0E8).
void colsfxCameraSnapShot(void);
// Ends every collision sound and unloads (leaving the world). Every stitch
// below stops with it; its handle is then dead, and freeing it does nothing.
void colsfxShutdown(void);

// The stitch player, for other sounds that use stitches (road noise's
// transitions and the like). Plays stitch `idx` of `type` with SND_Params `p`
// ([1] volume, [2] pitch, [3] azimuth); NULL when there is no such stitch, no
// setup, or the pool is full. Update it every frame; Playing turns false once
// every sample is done.
typedef struct ColsfxStitch ColsfxStitch;
ColsfxStitch* colsfxStitchPlay(int type, int idx, const int32_t p[5]);
bool colsfxStitchPlaying(const ColsfxStitch* x);
void colsfxStitchUpdate(ColsfxStitch* x, const int32_t p[5]);
void colsfxStitchFree(ColsfxStitch* x);
