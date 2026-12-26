// The retail collision world: ground heights, surface types and solid walls.
//
// NFSU2 does not collide against the geometry it draws. It ships a second, much
// coarser dataset authored alongside the art (retail's TopologyTree), and every
// question the physics asks about the world goes to that: what is the ground
// under this wheel, what is it made of, what is solid in front of the car, where
// may the camera sit. Guessing walls from the drawn mesh's slopes instead turns
// kerbs, ramps and shopfronts into phantom walls, so that is only the fallback
// when WORLD.NFST is missing.
//
// The whole of L4RA (6.7 MB) stays resident on the linear heap, so an answer
// never depends on which sections the renderer has paged in.
//
// The world is not one tree but one per drivable section, and a query reads only
// the tree of the section it is in, tracked by a TopologyCoordinate against
// retail's drivable outlines. This matters where roads cross over each other:
// the lower road's tree flags the deck above as stacked, while the deck's own
// tree calls it "the only surface here". A single merged grid lets the second
// answer win and lifts the car onto the deck.
//
// tools/topo_pack.py extracts the data and documents the retail format in full.
#pragma once

#include <3ds.h>
#include <stdbool.h>
#include <stddef.h>

#include "model3d.h"   // Model3DWall, MODEL3D_MAX_PROBES
#include "trackpoly.h"

typedef struct Topology Topology;

// The TopologyCoordinate a query goes through. Each remembers its section, its
// tree and the last few polygons it stood on, so things that move separately
// must not share one: a coordinate dragged between distant cars re-picks its
// section every query and answers a stacked junction for the wrong car.
//   CAR     the player's car
//   CAMERA  the camera's eye, often in another section than the car
//   LINE    walks the race route once at a race start (ailine_build)
//   AI0 + i AI car i
//   PROP    loose smokeable props (smokeable.c); retail gives them one each, but
//           they are few and near the cars that hit them
//   FLARE   finds the road under the world's lamps for their reflections
#define TOPO_COORD_AI_MAX 5
enum { TOPO_COORD_CAR, TOPO_COORD_CAMERA, TOPO_COORD_LINE, TOPO_COORD_AI0,
	TOPO_COORD_PROP = TOPO_COORD_AI0 + TOPO_COORD_AI_MAX, TOPO_COORD_FLARE,
	TOPO_COORD_COUNT };

// Where topology's own trace goes; shares world.c's sink, set alongside it.
void topo_set_log(void (*sink)(const char* msg));

// Loads WORLD.NFST from `dirPath`, the directory world_open() was given.
// Returns NULL when the file is missing or malformed, which is not fatal: the
// caller falls back to colliding with the drawn geometry.
Topology* topo_open(const char* dirPath);
void      topo_close(Topology* t);

// Memory the loaded data takes, in bytes.
size_t topo_bytes(const Topology* t);

// Makes solid the race barriers that belong to `trackId`, and no others. Every
// topology group is one race's barriers (BARRIERS_<track>,
// PLAYER_BARRIERS_<track>, BARRIERS_CAREER<stage>), laid across roads that are
// open the rest of the time. Retail switches them all off at load
// (TopologyManager::Init, Speed.elf 0x801f33fc) and back on only for the race
// being run (TrackLoader::InitTopologyAndSceneryGroups, 0x80196cb8;
// Car::SetupTopologyGroups, 0x80221858). The queries below skip a polygon whose
// group is off.
//
// `trackId` is TrackInfo +0x8A: 4000 in free roam, which names no group.
// `careerStage` is PlayerCareerState +0x71E4 in career free roam and -1 in a
// race, where retail leaves the career's barriers off. Until this is called only
// group 0 (always there) is solid. Returns how many groups it switched on; a
// version 1 WORLD.NFST has no table, so every group stays solid and this
// returns 0.
//
// It also clears every coordinate, as retail's new cars start with new ones.
int topo_set_groups(Topology* t, int trackId, int careerStage);

// The drivable section `coord`'s tree belongs to (1508, O08, for the tree
// O28), 0 when it is in none, -1 when the file has no section trees. For the
// debug log.
int topo_coord_section(const Topology* t, int coord);
// The tree's own section, the drivable one plus the LOD offset (1528, O28):
// the streamed section that carries the tree, and its event pack
// (emevents.h). 0 in none, -1 without section trees.
int topo_coord_tree_section(const Topology* t, int coord);

// Finds the ground under each of `n` XY points through coordinate `coord`, the
// way TopologyCoordinate::GetElevation does (Speed.elf 0x801f1484):
//
//   - the coordinate moves to the point, and on to another section's tree if
//     the point has left its own; its last four polygons are tried first;
//   - only polygons retail marks as road are considered -- `flags & 0x0a`
//     rejects walls and the non-road surfaces (roofs, verges, interiors)
//     before anything else is done with them;
//   - a polygon strictly containing the point and not part of a stack wins
//     immediately, whatever its height, which is what keeps a car on a plain
//     street from ever finding anything else;
//   - otherwise the highest candidate at or below `zMax` wins, and the search
//     stops once one lands within 4 m of it;
//   - if that finds nothing, the whole search runs again with no ceiling, so
//     a car that has ended up under the road still gets an answer rather than
//     falling forever.
//
// outZ/outHit/outN follow model3d_ground_z_multi()'s convention so the two are
// interchangeable: outHit[i] is set only for points that found ground and left
// alone otherwise. `outN`, when not NULL, is 3n long and receives the unit
// normal of the winning polygon. `outTerrain`, when not NULL, is n long and
// receives retail's terrain type for it (the byte TerrainTypeInfoTable is
// indexed by; 1 is road). Returns how many points found ground.
//
// A point outside every drivable section has no tree, and retail no ground
// there; the port reads the merged grid instead, as it does for a file older
// than version 3.
int topo_ground_probe(Topology* t, int coord, const float* xy, int n, float zMax,
	float* outZ, bool* outHit, float* outN, signed char* outTerrain);

// Collects the solid walls within `radius` of (`x`,`y`) whose height band
// overlaps [`zLo`,`zHi`], each reduced to the XY segment and band that world.c's
// collision solver works in. They are appended to `out`, which already holds
// `count`; the new count is returned.
// Same keep-the-nearest policy as model3d_walls_near(): a full buffer drops
// its farthest entry for any closer candidate, so what survives truncation is
// what the car is actually near. Unlike that function this is asked once for
// the whole world rather than once per resident section.
//
// The walls come from the tree of the section (`x`,`y`) is in, as
// BuildTrackPolygons (0x801f2d40) takes them, through coordinate `coord`.
int topo_walls_near(Topology* t, int coord, float x, float y, float radius,
	float zLo, float zHi, Model3DWall* out, int count, int max);

// Lists the polygons a car's body may touch inside `box` (min x, min y, max x,
// max y): every polygon whose own box meets it and whose group is on, whether
// road, wall or 0x08 surface (TopologyTree::BuildTrackPolygons, 0x801f2d40).
// Coordinate `coord` is placed at the box's middle, as SetInterestBBox
// (0x801f1198) does. At most `max` (retail's 160, TOPO_TRACK_POLYS_MAX), in
// retail's order: roads, walls, then the 0x08 surfaces. `ids` gets each one's
// index for topo_track_poly(), `boxes` (4 floats each, may be NULL) its box.
// Returns how many. Off every drivable outline the merged grid answers, as for
// the walls above.
#define TOPO_TRACK_POLYS_MAX 160
int topo_track_polys(Topology* t, int coord, const float box[4], u32* ids, float* boxes,
	int max);

// Decodes polygon `id` for the collision bodies (TrackPolygon's constructor,
// 0x801f0150). False for an index out of range or a polygon with no area, which
// has no normal to collide along.
bool topo_track_poly(const Topology* t, u32 id, TrackPoly* out);
