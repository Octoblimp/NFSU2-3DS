// The world animations: the scenery that moves by itself, which is the jets over
// the city, the elevated graffiti trains, the tower cranes, the sweeping
// spotlights, the pub's sails and the shop doors (retail's CWorldAnim* system).
//
// Retail: a WorldAnimInstance places a tree of entities, each a SpaceNode
// whose CWorldAnimCtrl plays an EAGL anim into the node's local matrix; an
// entity with a model draws it through a WorldModel at the node's world
// matrix. World::DoTimestep runs CAnimPlayer::UpdateTime -> each entity's
// UpdateTimeStep (Speed.elf 0x80048b00): AdvanceAnimTime (0x800557e4) always,
// and the pose (UpdateAnimPose 0x80055b48, BuildSQT 0x802a7078) only for an
// instance with flag 0x2000 or, with no trigger zone, whose box is in view.
// RenderWorldModels (0x8024d3d0) draws each model with no LOD, culled by its
// pixel size at radius 35 and its box in the view. tools/re/wip239/NOTES.md
// has the whole spec.
//
// tools/track_pack.py (world_anim.py) writes TRACKS/L4RA/WORLD.NFSW, holding the
// trees, the instances and a pose per frame, and bakes the models into the
// pinned section WANIM. world_draw() never draws that section itself; this
// draws each model out of it through its entity's matrix (model3d_draw_instance).
//
// L4RB's FwdRev tree plays from the load on. The shop doors' trees (the ones
// with a trigger zone, file version 3) hold frame 0 until a shop NIS's
// DOOR_POSITION event names their zone (worldanim_door); a version 2 file (L4RD)
// has no doors, and the scenery's stand-ins are drawn there.
// (L4RD) has no doors -- their scenery stand-ins draw them there.
#pragma once

#include <3ds.h>
#include <citro3d.h>

#include "world.h"

typedef struct WorldAnims WorldAnims;

// Loads the animations, with every one at time 0. NULL when the file is missing
// or malformed, which `log` is told; not fatal. Open a fresh one per world load.
// `track` and `reversed` are TheRaceParameters' +0 and +4 (free roam: 4000,
// forward): an instance's race gate picks the tracks it is made for, and a
// FwdRev tree runs backwards on a reversed race.
WorldAnims* worldanim_open(const char* path, int track, bool reversed,
	void (*log)(const char* msg));
void        worldanim_close(WorldAnims* a);

// Advances every animation by `dt` seconds, then poses the ones that need it
// (World::DoTimestep's share). The view test uses the last frame's
// view-projection.
void worldanim_update(WorldAnims* a, const World* w, float dt);

// Draws every entity's model, culled as retail culls it (RenderWorldModels).
// Called from world_draw(). `vp` is kept for the next update's view test.
void worldanim_draw(WorldAnims* a, const World* w, const C3D_Mtx* vp, float ambient,
	float gain, float invGamma);

// Moves a shop's doors, for a shop NIS's DOOR_POSITION event: every instance
// whose trigger zone is `zone`. `time` > 0 frames plays each door's next leg over
// that long; 0 snaps it to `pos`, 1 open or 0 shut. Returns how many instances it
// moved. (BroadcastEventToWorldAnims, Speed.elf 0x8004a104, to
// SetAnimToNormalizedPosOverTime, 0x80056da8.)
int  worldanim_door(WorldAnims* a, u32 zone, float pos, float time);
// Where an animated entity is now, as its node's world translation, and whether
// it is waiting out a start or loop delay (GetAnimPosition, Speed.elf
// 0x80055E80). `id` picks the instance (WorldAnimInstance +0) and `nameHash` the
// node, root or child. False when no such instance was made (another set, the
// race gate), it has no such entity, or the file predates version 4.
bool worldanim_position(const WorldAnims* a, u32 id, u32 nameHash, float pos[3],
	bool* delaying);
// While on, every door is posed each update (retail: the NIS is playing or
// the 10 s door timeout after it runs); off, a door keeps its last pose.
void worldanim_force_pose(WorldAnims* a, bool on);

// For the log: instances, entities with a model, the models found in WANIM,
// and the entities the last draw drew and the last update posed.
typedef struct {
	int instances, drawable, models, found, drawn, posed;
} WorldAnimStats;
void worldanim_stats(const WorldAnims* a, WorldAnimStats* out);
