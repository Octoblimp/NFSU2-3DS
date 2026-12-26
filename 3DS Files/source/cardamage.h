// A car's damage: 32 sectors round the body collect hits, and 15 breakable items break as
// their sector's damage grows (retail CarDamage, Speed.elf 0x8024C3A4, and BodyDamage).
//
// What the port shows of it is the cracked windows and the break effects. Retail's body
// deformation (vertex chunk 0x34030) ships in no PC car, and its wobbling parts are
// switched off in both builds.
//
// Damage collects from every impulse the body takes (in all races but a drift, and in free
// roam), but shows only once something makes it visible: the crash camera or a drag race's
// totalled car.
#pragma once

#include <3ds/types.h>
#include <stdbool.h>

#include "carsim.h"

#define CARDAMAGE_SECTORS 32
#define CARDAMAGE_ITEMS   15
// Items 8..13 are the glass: front, rear, left front, left rear, right front, right rear.
#define CARDAMAGE_GLASS0  8
#define CARDAMAGE_WINDOWS 6

typedef struct {
	u8   sector[CARDAMAGE_SECTORS];     // damage, 0..128 (128 = full)
	s8   itemSector[CARDAMAGE_ITEMS];   // the sector each item is in, -1 for no marker
	u32  state;                         // each item's level 0..3, 2 bits an item
	u32  applied;                       // the state last shown
	bool visible;                       // whether damage shows on the car
	u32  fresh;                         // newly broken items, a bit each (cardamage_take_breaks)
	float lo[2], hi[2];                 // the render box, car space x and y
} CarDamage;

// The hash of the position marker that places each item on the car's models.
extern const u32 cardamage_item_marker[CARDAMAGE_ITEMS];

// Whether damage collects in this race at all (TheRaceParameters +0x38). While off, hits
// are ignored and every item reads as undamaged.
void cardamage_set_collecting(bool on);

// Sets up a new car's damage. `lo`/`hi` are its render box in plan, `itemXY` each item's
// marker position in car space, read only where `itemMask` has the item's bit.
void cardamage_init(CarDamage* d, const float lo[2], const float hi[2],
	const float (*itemXY)[2], u32 itemMask);
// Back to undamaged and hidden; the box and the items are kept.
void cardamage_reset(CarDamage* d);

// Damages the car by a collision impulse (either sign) at world point `pos`. `s` is the
// car's simulation, for its pose and mass (CarCollisionBody::AddDamage 0x801B0488).
void cardamage_impulse(CarDamage* d, const CarSim* s, const float pos[3], const float imp[3]);

// Full damage everywhere, and none (SetDamageToFull 0x8024C988, SetDamageToZero 0x8024C9E4).
void cardamage_full(CarDamage* d);
void cardamage_zero(CarDamage* d);
void cardamage_set_visible(CarDamage* d, bool on); // SetVisibleDamageEnabled (0x8024C4A4)
// The items that moved to a new, non-zero level since the last call, a bit an item; the
// call clears them. The caller fires each one's cardamage_item_effect() at
// cardamage_break_intensity[cardamage_item_level()].
u32 cardamage_take_breaks(CarDamage* d);
int cardamage_item_level(const CarDamage* d, int item);
// The CarEffect an item sets off when it breaks (0 for a bad index).
int cardamage_item_effect(int item);
// How strong that effect is, by the item's level (BreakableCarDamageIntensities 0x8037233C).
extern const float cardamage_break_intensity[4];

// How cracked window `w` (0..5, order as above) looks, 0..3.
int cardamage_window(const CarDamage* d, int w);
