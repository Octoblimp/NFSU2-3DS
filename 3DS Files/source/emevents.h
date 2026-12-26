// The world's event triggers: spheres a car sets off as it drives into them. In
// this city they are all sound spheres, 12 m round a lamp post, a pillar or a
// tree, and make the roadside wooshes (carsfx.c).
//
// Each streamed section has a pack of triggers with an AABB tree over them.
// tools/emevents_pack.py copies the packs from STREAML4RA.BUN (chunk 0x80036000)
// to TRACKS/L4RA/WORLD.NFSE; without that file nothing is set off.
//
// Retail: LoaderEventManager (Speed.elf 0x8020D284) hangs a pack on its loaded
// section, and Car::TriggerEvents (0x80221A10) tests a point 0.15 s ahead of the
// car against its own section's pack.
#pragma once

#include <3ds.h>
#include <stdbool.h>

// One trigger, 24 bytes, exactly as WORLD.NFSE holds it. The offsets are those of
// retail's 0x20-byte original (emevents_pack.py).
typedef struct EmEvent {
	u32   eventId;    // EVENT_ID, +0x04
	u32   nameHash;   // +0x08, bStringHash of what it is round
	float pos[3];     // +0x10
	float radius;     // +0x1C
} EmEvent;

#define EM_EVENT_SOUND_SPHERE 0x10007u

// The most triggers one call collects, as in retail.
#define EMEVENTS_MAX 40

typedef struct EmEvents EmEvents;

// Loads the file. NULL when it is missing or malformed, which `log` is told; the
// game runs on without triggers.
EmEvents* emevents_open(const char* path, void (*log)(const char* msg));
void      emevents_close(EmEvents* db);

// Finds the triggers of section `section` whose sphere holds point `p`: writes at
// most `max` of them to `out` and returns the count. `loaded` says whether a
// section is streamed in (NULL = always); one that is not gives nothing
// (emTriggerEventsInSection, 0x8020DB34).
int emevents_trigger(const EmEvents* db, const float p[3], int section,
	bool (*loaded)(int section, void* ud), void* ud, const EmEvent** out, int max);
