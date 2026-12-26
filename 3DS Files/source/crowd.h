// The crowd of people in the race-end cutscenes.
//
// Retail's Scene_EndingNis0N scenes stand a crowd of CBasicCharacterAnimEntity
// (0x37040) round the winner's car: EAGL solids skinned to the Bip02 / Bip03
// skeletons and played by CAnimCtrl. tools/crowd_pack.py bakes a scene into a
// .crowd file (its docstring is the format); this loads one and draws it.
//
// The skinning is retail's: per bone local = qt(q, t), global = local x
// parentGlobal, S = invBind x global, a vertex v' = sum w * (v x S_bone), all
// row vectors; then the entity's placement matrix and the scene's. It is done
// on the CPU into a per-entity copy of the model's vertex pool and drawn with
// the car (lit) shader.
//
// Playback (CAnimCtrl): the key position is max(0, t - delay) x 30 x speed x 0.5. It runs
// once to the range's end (the last key, or with flags & 0x40 the entity's SetLoopRange),
// then loops inside the range when flags & 0x20, or holds the end. Between keys the
// quaternion is nlerped (shortest arc) and the translation lerped. The car tracks run at
// t x 15 keys, clamped at their last key.
#ifndef CROWD_H
#define CROWD_H

#include <3ds.h>
#include <citro3d.h>
#include <tex3ds.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct Crowd Crowd;

// Loads `path` (e.g. sdmc:/nfsu2data/NIS/EndingNis01.crowd). NULL, with `log`
// told why, when the file is missing or malformed.
Crowd* crowd_load(const char* path, void (*log)(const char*));
void crowd_free(Crowd* c);

// The scene chunk the file carries (the bundle's 0x80037020, header included)
// for nis_load_mem(); NULL when absent.
const void* crowd_scene_chunk(const Crowd* c, uint32_t* bytes);

int crowd_entity_count(const Crowd* c);
int crowd_car_count(const Crowd* c);

// Sets the scene time `t` (seconds) at which the next crowd_draw() poses the crowd.
void crowd_update(Crowd* c, float t);

// Poses (skins) and draws every entity in view of `vp`; one out of view is
// neither. Writes the vertex pools the GPU reads, so call it after
// C3D_FrameBegin (C3D_FRAME_SYNCDRAW: the last frame's draws are done). An
// entity already posed at this `t` is not skinned again. `scene` is the
// scene's placement, rows as axes and row 3 the origin (row-vector
// convention, as the entity matrices).
void crowd_draw(Crowd* c, const C3D_Mtx* vp, const float scene[4][3]);
// How many entities the last crowd_draw() drew.
int crowd_in_view(const Crowd* c);

// Sets the function that answers the ground height under `p` (world space); it returns
// false for none, which leaves the entity where it is. NULL turns the follow off. Each
// person is stood 0.05 m over the ground under bone 1: the first answer is used as it is,
// then the height moves halfway towards each new one (retail CBasicCharacterAnimEntity
// Init 0x8004FB0C, UpdateTimeStep 0x80050204).
void crowd_ground_source(bool (*fn)(const float p[3], float* outZ));

// Finds the flares the flag girls hold at scene time `t`, in world space: `pos` is the lit
// end, `dir` the flare's axis (not unit length). `scene` as for crowd_draw(). Returns how
// many, at most `max`, two per girl (retail CreateFlares, Speed.elf 0x80050DCC).
int crowd_flares(Crowd* c, float t, const float scene[4][3], float pos[][3], float dir[][3],
	int max);

// Builds a ground shadow quad for each person the last crowd_draw() drew. It runs between
// the feet (bones 5 and 8, or 5 and 9 on a 35-bone skeleton), 0.25 m past each and 0.35 m
// to either side, with every corner dropped onto the ground and lifted 0.05 m. The corners'
// UVs are (0,0) (1,0) (1,1) (0,1). Returns how many, at most `max`; 0 when the scene has no
// shadow texture (retail RenderEffects, Speed.elf 0x80050884, SPEED2.EXE 0x433220).
int crowd_shadow_quads(Crowd* c, float (*quad)[4][3], int max);
// The shadow texture, CHARACTERSHADOW (black, its alpha the shadow); NULL with none.
const C3D_Tex* crowd_shadow_tex(const Crowd* c, const Tex3DS_SubTexture** sub);

// Number of keys in car track `idx` (ZPM_Car`idx + 1`, 15 a second), 0 with no track.
int crowd_car_keys(const Crowd* c, int idx);

// Car track `idx`'s pose at scene time `t`, in scene space: `rot` rows are
// the car's axes, `pos` its origin. False when the scene has no such track.
bool crowd_car_pose(const Crowd* c, int idx, float t, float rot[3][3], float pos[3]);

#endif
