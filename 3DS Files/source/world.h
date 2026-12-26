// The city: streaming, drawing and collision. The retail world is 393 streamed sections
// (118 MB for L4RA), of which only those around the car fit in memory.
//
// tools/track_pack.py converts the sections and writes WORLD.NFSX, an index of their
// bounding boxes and sizes, and WORLD.NFSZ, the archive of the sections and their shared
// texture bank. This module reads the index, keeps the sections near the car resident
// and drops the rest. Nothing is decoded here: a section is an ordinary baked-lighting
// Model3D, already in GPU order, drawn by scene.v.pica.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "model3d.h"
#include "trackpoly.h"

typedef struct World World;

// Where the module's log lines go: main.c hands over its log function at startup. NULL
// (the default) is silent.
void world_set_log(void (*sink)(const char* msg));

// Opens the world in `dirPath`, the absolute directory holding WORLD.NFSX and WORLD.NFSZ,
// e.g. "sdmc:/nfsu2data/TRACKS/L4RA". NULL when either is missing or malformed, or the
// archive was built from another index; world_open_error() then says which, in a line
// that fits on the screen. No section is loaded until the first world_update().
World* world_open(const char* dirPath);
void   world_close(World* w);
const char* world_open_error(void);   // "" after an open that worked

// Reads the retail visible-section tables out of the track's resident file
// (`<GameDir>/TRACKS/L4RA.BUN`, straight from the PC install). From then on
// world_update() finds the drivable section the car is in and world_draw() draws only the
// sections retail lists as visible from it. Returns false without the file, and then
// every resident section in range is drawn.
bool world_load_visibility(World* w, const char* bunPath);

// Whether the section numbered `number` (retail's letter * 100 + n, "A21" -> 121) is
// resident. The light database asks this, since a section's light pack only counts while
// the section is loaded (lightdb.h).
bool world_section_loaded(const World* w, int number);

// The numbers (as above) of the resident sections visible from `eye`, at most `max` into
// `out`, in the retail list's order; the lamp flares walk these. 0 without L4RA.BUN's
// tables or before the car has been found in a drivable section.
int world_visible_loaded(const World* w, const float eye[3], u16* out, int max);

// The section that topology coordinate `coord` (TOPO_COORD_CAR, ...) is on, numbered as
// above, plus the LOD offset (M36 for M16). Its event pack holds the triggers round the
// car (emevents.h, Car::TriggerEvents). 0 in none, -1 without the topology's section
// trees.
int world_topo_section(const World* w, int coord);

// Pages sections around `pos` (world metres, retail's +Z-up space) for a car moving at
// `vel` (m/s; NULL is standing still). Starts at most one section's read per call, on the
// loader thread.
//
// With the visible lists loaded the order is retail's TrackStreamer: the lists of the
// drivable section the car is in and of the one 1.5 s ahead are wanted, and those of the
// sections around it are read ahead into spare memory. Nothing wanted is ever evicted;
// what nobody wants goes oldest first, when its memory is needed. Without the lists, it
// loads the nearest missing section inside a radius. Returns true when the resident set
// changed.
bool world_update(World* w, const float pos[3], const float vel[3]);

// Whether a section is being read or bound this frame (IsWorldDataStreaming). The rain
// holds its thunder back meanwhile.
bool world_streaming(const World* w);

// The blocking form of world_update(), for filling the world behind a loading screen.
// Loads only what is wanted at `pos`; read-ahead is left for later. Call it until it
// returns false: true means it did something, and the next call may find more to do.
bool world_prime(World* w, const float pos[3]);

// For a jump to another place (a race start, a return to free roam, a reset): drops every
// resident section the streamer has no use for at `pos`, before world_prime() fills in
// what is wanted there. Far scenery stays.
void world_retarget(World* w, const float pos[3]);

// What world_prime() calls while it waits on a read, to draw a frame of the loading
// screen that is up. NULL (the default) waits without drawing.
void world_set_prime_tick(void (*tick)(void* ud), void* ud);

// Draws every resident section within the draw radius of `pos` through `vp`.
// `ambient`/`gain`/`invGamma` are scene.v.pica's exposure controls, as passed
// to model3d_draw_scene().
void world_draw(const World* w, const C3D_Mtx* vp, const float pos[3],
	float ambient, float gain, float invGamma);

// Draws the scenery for one face of the car's env map, from `eye` along unit `fwd`
// through the 90-degree face camera `vp`: the instances retail puts in its env views, at
// their env model. The target and viewport are the caller's. Returns the triangles drawn.
u32 world_draw_env(const World* w, const C3D_Mtx* vp, const float eye[3],
	const float fwd[3], float ambient, float gain, float invGamma);

// Draws the scenery of the road's reflection (reflection.h): the env set less the
// terrain, each instance mirrored about its own origin. `vp` is the player's view, `pos`
// as in world_draw(), and world_set_lod_view() must be set. The target and viewport are
// the caller's. Returns the triangles drawn, and the mirror changes they took in
// `outMirrors` (may be NULL).
u32 world_draw_reflection(const World* w, const C3D_Mtx* vp, const float pos[3],
	float ambient, float gain, float invGamma, u32* outMirrors);

// For the smokeable props (smokeable.c): a number for the section's current load, new
// each time its model goes in and 0 while it has none, so a caller holding its instances
// knows when they went away.
u32 world_section_serial(const World* w, int number);
// The instance of section `number` (any of its parts) whose translation is
// `pos`: its model and index. False when the section is out or has none.
bool world_find_instance(const World* w, int number, const float pos[3],
	Model3D** outModel, u32* outInst);
// For the props' light flares (carlights.h): which model the last world_draw() drew the
// instance of section `number` at translation `pos` with. 1 is its A, 2 its B, 0 neither
// or the section is out, -1 (once a load) not there. `serial`, `model` and `inst` are the
// caller's, zeroed to start, and remember the instance across frames. It is looked for
// again when the section's load changes, a few a frame at most (0 meanwhile).
int world_instance_lod(const World* w, int number, const float pos[3], u32* serial,
	Model3D** model, u32* inst);
// The world animations' models (worldanim.c). track_pack.py bakes them into the pinned
// SECTION_ANIM sections, WANIM and any WANIM.n it was split into, which world_draw() never
// draws itself. How many parts there are, and part `part`'s model with its load's serial
// (as world_section_serial); NULL and 0 while it is out.
int world_anim_parts(const World* w);
Model3D* world_anim_part(const World* w, int part, u32* serial);
// Called at the end of world_draw(), after both phases, with the cull planes
// off and the LOD view still set: the props a car knocked loose. NULL: none.
// `w` is the world being drawn, for the callback's section checks.
typedef void (*WorldPropDraw)(const World* w, const C3D_Mtx* vp, float ambient,
	float gain, float invGamma, void* ud);
void world_set_prop_draw(WorldPropDraw fn, void* ud);

// The camera the scenery's and cars' levels of detail are picked from: its position, unit
// forward vector, and field of view in the game's 16-bit angle units. Each scenery
// instance then takes its A model, its B model or nothing by retail's rule (DrawAScenery;
// see model3d.c). Set it before world_draw() each frame; NULL draws every instance at A.
void world_set_lod_view(const World* w, const float eye[3], const float fwd[3],
	float fovU16);

// The level of detail to draw a car at from that view: 0 (A) .. 3 (D), never below
// `minLod`, or -1 for a car too small on screen to draw at all, shadow, neon and flares
// included. `minLod` with no view set or DbgNearLod on (CarRenderInfo::Render).
int world_car_lod(const World* w, const float pos[3], int minLod);
// PORT: the same for traffic, which keeps each level for one swap size longer than retail
// (A out to about 30 m instead of 13), so the cars beside the player's are detailed ones.
int world_traffic_lod(const World* w, const float pos[3], int minLod);
// A car's size on screen in pixels, 0 with no view set (eView::GetPixelSize).
int world_car_pixels(const World* w, const float pos[3]);
// How far a car at level C is from B's swap size down to C's: 1 at B's, 0 at C's. The
// hull shadow of a car at C fades by it (carshadow_draw_hull).
float world_car_lod_c_fade(const World* w, const float pos[3]);
// The same for world_traffic_lod()'s C (its own B and C swap sizes).
float world_traffic_lod_c_fade(const World* w, const float pos[3]);

// A fallback place to put a car: the middle of the index's densest street section, facing
// the middle of the world. Returns false on an empty index.
bool world_spawn(const World* w, float out[3], float* outYaw);

// Diagnostic: replaces BANK_LOD_BIAS for bank textures acquired from now on, and turns
// the mip chains on. A texture already resident keeps the bias it was made with.
void world_set_lod_bias(float bias);
// Diagnostic (DbgTexBase): the mip level the next world_open() uploads its textures from,
// 0..3, instead of the one it measures room for; -1 measures.
void world_force_tex_base(int level);
// Whether the loader thread reads a section's vertices and indices straight into its GPU
// pools (DbgSplitLoad).
void world_set_split_load(bool on);
// Diagnostic: skip the far scenery, draw every scenery instance at its A model whatever
// its size on screen, and/or turn the cull inside sections off.
void world_set_draw_debug(bool noFarScenery, bool nearLod, bool noCull);
// Whether world_draw() starts the GPU on the frame while still recording the rest
// (world.c's "GPU kicks"). On by default; DbgNoKick turns it off.
void world_set_gpu_kicks(bool on);
// How a kick flushes the heap: false cleans the cache straight through the kernel (the
// default), true flushes it through GSP (DbgGspFlush).
void world_set_gsp_flush(bool on);
// One kick outside world_draw(), when kicks are on. main.c uses it at the world frame's
// stage boundaries for the first frames after entering, so that a stalled list in
// gpuwatch.c's report names its stage. Flushes the heap; counts towards
// world_gpu_frame_end()'s total.
void world_gpu_kick(void);
// A kick with no heap flush after the frame's first, for lists that draw only what the
// last flush covered (the env map's faces and fold). Does nothing near KICK_MAX.
void world_gpu_kick_clean(void);
// world_gpu_kick() for the lists ahead of world_draw() (the road's reflection), whose
// vertices the CPU may have just written, so it flushes every time. Does nothing near
// KICK_MAX, which leaves world_draw() room for its own.
void world_gpu_kick_early(void);
// Which bank textures go in VRAM: 0 none, 1 the ground's, 2 the ground's and then the
// rest while there is room (the default). Takes effect at the next world_vram_tick().
void world_set_vram_tex(int mode);
// Keeps the bank textures in VRAM as the mode says: re-sorts the whole bank after a mode
// change, and otherwise moves up to 256 KB more in every 16 frames as room appears. Call it between frames, before C3D_FrameBegin(): the
// moves are DMA copies that wait for the GPU's queue, and on hardware the CPU may not
// write VRAM itself.
void world_vram_tick(World* w);
// Call right before the C3D_FrameEnd() of a frame that may have drawn the world. Returns
// how many kicks the frame issued and clears the count. When that is not 0, this has
// flushed the linear heap, waited for the kicked lists and stopped the queue, so pass
// GX_CMDLIST_FLUSH to make C3D_FrameEnd() skip its own flush. *outFirstTick is then the
// first kick's svcGetSystemTick(), where the GPU's time on the frame starts.
int world_gpu_frame_end(u64* outFirstTick);
// The ticks the kicks' whole-heap cache flushes took, and how many there were, since the
// last call (which clears them).
void world_flush_stats(u64* ticks, u32* count);
u64  world_gpu_idle_take(void);   // ticks the GPU waited on the CPU between kicks; clears
// Whether bank textures uploaded from now on take their mip chains. On by default.
void world_set_mip_chains(bool on);
// Diagnostic (DbgGpuSweep): let the ground textures (roads, sidewalks, plazas), which
// normally sample their base level only, use the chain too. Applied by the next
// world_set_tex_mode().
void world_set_ground_mips(bool on);
// Diagnostic: which levels of the mip chains the GPU may sample, applied to every
// resident texture at once and to each one uploaded after. Does nothing without chains.
typedef enum {
	WORLD_TEX_BASE,      // level 0 only
	WORLD_TEX_CHAIN,     // the whole chain, ground excepted: what ships
	WORLD_TEX_TO_1,      // the chain, no further down than level 1
	WORLD_TEX_TO_2,      // no further down than level 2
	WORLD_TEX_SMALLEST,  // the last level only: texture fetch all but free
} WorldTexMode;
void world_set_tex_mode(World* w, WorldTexMode mode);
// The bank textures' magnification and minification filter, bilinear or point, for every
// resident texture and each one uploaded after (g_TextureFiltering). The mip filter stays
// linear.
void world_set_tex_filter(World* w, bool linear);

// Height of the road surface under `pos`. `headroom` is how far above `pos[2]` a surface
// may still count: enough for a car a little way into a rise to climb it, while an
// overpass overhead is ignored. False when nothing drivable is under the point, and the
// caller should keep the height it has.
bool world_ground_z(const World* w, const float pos[3], float headroom, float* outZ);

// The same query for up to MODEL3D_MAX_PROBES points at once, as for a car's four wheel
// contacts; much cheaper than one call per point. `xy` is n interleaved pairs and `zMax`
// the absolute ceiling, not a headroom. outZ/outHit are n long and filled in here, and
// `outN` (3n long, may be NULL) gets each hit's unit surface normal, straight up for a
// miss. Returns how many points found ground; the caller should hold the height it has
// for one that did not.
int world_ground_probe(const World* w, const float* xy, int n, float zMax,
	float* outZ, bool* outHit, float* outN);

// What a world_collide() call saw, for the debug readout: whether a stuck car is against
// one wall or inside a hundred, and how high off the road the thing stopping it is.
// Optional; pass NULL in the normal path.
typedef struct {
	int   gathered;    // segments within reach of the move
	int   blocking;    // pushes applied, counting each relaxation pass
	float firstZLo;    // the first pusher's band, relative to the query's zLo
	float firstZHi;
} WorldCollideInfo;

// Moves the car's oriented footprint from `from` to `to` without letting it through the
// walls. `to`'s XY is corrected in place; its Z is left to the ground probe. Returns
// whether a wall pushed it.
//
// `yaw` orients the footprint and `halfLength`/`halfWidth` size it, from the car record's
// body box. [`zLo`,`zHi`] is the band of the body in world heights; a face that ends below
// it is a kerb to be climbed, not a wall.
//
// Only the part of the move into a wall is taken away, so a car that clips one at an
// angle slides along it. `outNormal` (optional) gets the unit XY direction of the hardest
// push, for the physics to take the speed out of the crash. `outArm` (optional) gets where
// that push touched the footprint, as an XY offset from its centre: the lever arm the wall
// impulse turns the car with.
bool world_collide(const World* w, const float from[3], float to[3],
	float yaw, float halfLength, float halfWidth, float zLo, float zHi,
	float outNormal[2], float outArm[2], WorldCollideInfo* info);

// world_ground_probe() and world_collide() for any topology coordinate: the two above are
// these with TOPO_COORD_CAR, and AI car i is TOPO_COORD_AI0 + i. `outTerrain` (n long, may
// be NULL) gets each hit's terrain type, as topo_ground_probe() gives it; the mesh
// fallback has none and leaves ROAD (1).
int world_ground_probe_coord(const World* w, int coord, const float* xy, int n,
	float zMax, float* outZ, bool* outHit, float* outN, signed char* outTerrain);
bool world_collide_coord(const World* w, int coord, const float from[3], float to[3],
	float yaw, float halfLength, float halfWidth, float zLo, float zHi,
	float outNormal[2], float outArm[2], WorldCollideInfo* info);
// The solid walls world_collide_coord() would gather around (x, y), nearest first when
// more than `max` are in reach. Used by the AI line's wall pass (ailine_build). Topology
// only: 0 for a pack without one.
int world_walls_near_coord(const World* w, int coord, float x, float y, float radius,
	float zLo, float zHi, Model3DWall* out, int max);
// The car's collision polygons: topo_track_polys() and topo_track_poly() through
// coordinate `coord`. -1 and false without topology, and the car then keeps to
// world_collide().
int world_track_polys_coord(const World* w, int coord, const float box[4], u32* ids,
	float* boxes, int max);
bool world_track_poly(const World* w, u32 id, TrackPoly* out);

// Keeps a chase camera's eye out of the walls the car collides with. `target` is the
// car's middle; `eye` is moved in place, and the return says whether it was
// (CameraMover::MinGapTopology).
bool world_camera_gap(const World* w, const float target[3], float eye[3]);

// Which race's barriers stop the car, and which barriers, start/finish lines and shop
// beams are drawn: topo_set_groups() on the collision set and scenery_set_groups() on the
// drawn one (see topology.h and scenery.h). Free roam is track 4000 with the career
// stage; a race is its track with stage -1. `hasCareerCar` matters on career stage 0 only;
// `reverse` is the race running backwards.
void world_set_groups(World* w, int trackId, int careerStage,
                      bool hasCareerCar, bool reverse);

int  world_section_count(const World* w);
int  world_resident_count(const World* w);
// How many sections the last world_draw() submitted after distance and frustum culling.
int  world_drawn_count(const World* w);
// How many scenery instances the last world_draw() drew at their A model and at their B,
// for the debug readout. Zeros for a pack with no instance tables.
void world_drawn_lod(const World* w, u32* outA, u32* outB);
// Draw calls and triangles submitted by the last world_draw(), after the culling inside
// each section. The car, the shadow and the skydome are not in it.
void world_drawn_submitted(const World* w, u32* outCalls, u32* outTris);
// Memory the resident sections and bank textures take, and the most they may.
u32  world_resident_bytes(const World* w);
u32  world_budget_bytes(const World* w);

// Shared texture bank pixels currently uploaded, and how many mip levels the upload skips
// off the top of every chain (0 = the packed resolution). The base level is worked out
// from the linear heap the console granted, so it can differ between consoles.
u32  world_bank_bytes(const World* w);
u32  world_tex_base_level(const World* w);

// Name of the resident section containing `pos` ("C22"), or NULL. For the debug overlay.
const char* world_section_at(const World* w, const float pos[3]);
