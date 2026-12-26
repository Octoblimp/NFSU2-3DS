// The props a car can knock over: crash barrels, street signs, bins, water barrels. The
// game calls them Smokeables, and one not hit yet a "virgin".
//
// A virgin is ordinary scenery with a static collision box. The first car to touch the box
// converts it (ConvertToSmokeable, Speed.elf 0x801D2ED8): the scenery instance is hidden
// and a rigid body takes its place, with the mass and inertia of its SmokeableInfo. Cars
// push that body (carsim_prop_contact); it falls, tumbles, settles and goes to sleep. It is
// cleared away once it is far from the player and the pool runs short, and its scenery stays
// hidden until the world is loaded again. A prop that was touched but never woke turns back
// into a virgin after 2 s.
//
// The data is TRACKS/L4RA/WORLD.NFSK, written by tools/smokeable_pack.py. Without it cars
// drive through the props.
#pragma once

#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

#include "afx.h"
#include "carsim.h"
#include "world.h"

typedef struct Smokeables Smokeables;

// Loads the props, all of them virgins; call once per world load. NULL, with a log line,
// when the file is missing or malformed, which is not fatal.
Smokeables* smokeable_open(const char* path, void (*log)(const char* msg));
void        smokeable_close(Smokeables* s);

// The particle system for the props' emitters (the water out of a knocked barrel), or NULL
// for none. It must outlive `s`. Without prop groups in ACIDFX.nfsa there are no particles.
void        smokeable_set_afx(Smokeables* s, Afx* a);

// One frame's step, after the cars have moved and before their contacts: virgins follow
// their sections in and out, loose props move, settle and time out, and far ones are
// cleared away. `player` is the point those distances are measured from.
void smokeable_update(Smokeables* s, World* w, const float player[3], float dt);

// Tests one car against the props, once its pose for the frame is final: converts each
// virgin its swept body touches, then runs carsim_prop_contact() on the loose props in reach.
void smokeable_car(Smokeables* s, World* w, CarSim* car, float dt);

// Draws the loose props, each as its scenery instance moved to where the body now is. A
// world_set_prop_draw() callback; `ud` is the Smokeables.
void smokeable_draw(const World* w, const C3D_Mtx* vp, float ambient, float gain,
	float invGamma, void* ud);

// For the log. `active` is the props loose now; the rest count since the world opened.
typedef struct {
	int active, converted, woken, reverted, killed;
} SmokeableStats;
void smokeable_stats(const Smokeables* s, SmokeableStats* out);
