#pragma once
#include <3ds.h>
#include <stdbool.h>

// The cars' collision hulls, out of GLOBAL/CARHULLS.nfsg (made by tools/hull_pack.py from
// each car's GEOMETRY.BIN). carsim.c meets the world and other cars with them.
//
// A hull is a convex point set in model space as authored: +X front, +Y left, +Z up; the
// centre of gravity is not taken off. Retail finds it by name hash, "<CAR>_CV", unless a
// fitted body kit's part names its own (CarCollisionBody, Speed.elf 0x801AFAD4). The
// traffic records all share one generic body box, so the hull is the only place a sedan, a
// van and a bus differ in shape.
//
// Body kits' own hulls are not packed: a car with a kit keeps its stock hull.

#define CARHULL_MAX_VERTS 64

// Reads CARHULLS.nfsg from the folder of `bunPath` (GLOBALB.BUN), once; later calls do
// nothing. Without the file every car uses its record's body box.
void carhull_load(const char* bunPath);

// How many hulls the file held, for the load log.
int carhull_count(void);

// The hull of the car called `name` (its CarTypeInfo name). Returns the vertex count, 0 if
// it has none, and points `*verts` at three floats a vertex, valid for the session.
int carhull_find(const char* name, const float** verts);
