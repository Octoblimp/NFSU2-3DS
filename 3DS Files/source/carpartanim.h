// The car's opening parts: the hood, trunk and door swings played in the customisation
// shops. carkit.c tags which batches each location moves; this works out the matrices
// model3d_set_car_parts() takes. The keyframes come from CARS/<CAR>.nfsa, packed by
// tools/carpartanim_pack.py from the car's PARTS_ANIMATIONS.bin.
//
// Retail: CarAnimManager / CAnimCarPartsScene (SpeedPS.elf 0x80230870 AnimateCarPart,
// 0x80052a70 TriggerCarPartAnimation, 0x800537e4 GetCarPartAnimMatrix).
#pragma once

#include <stdbool.h>
#include "model3d.h"

// Locations (retail CarAnimLocation).
enum { CARANIM_HOOD = 0, CARANIM_TRUNK = 1, CARANIM_DOOR_LEFT = 2, CARANIM_DOOR_RIGHT = 3 };
// States (retail CarAnimState). A location that never moved is closed.
enum { CARANIM_OPEN = 0, CARANIM_CLOSED = 1, CARANIM_OPENING = 2, CARANIM_CLOSING = 3 };

// Loads CARS/<car>.nfsa under dataRoot and shuts every part. False (and
// every part shut for good) when the car has none.
bool carpartanim_load(const char* dataRoot, const char* car);
void carpartanim_unload(void);
bool carpartanim_loaded(void);

// Sets how the fitted parts open; used the next time a part moves.
//   hoodStyle  0 one piece, 2 split left/right (hood kit 5), 4 split front/back (kit 5
//              with VERTSPLIT)
//   hood22     a _STYLE22_HOOD(_CF) part, whose halves run at 0.75 and 1.25
//   doorStyle  0 regular, 1 scissor, 2 suicide, or 2 + the widebody kit (1..4) for a
//              scissor door on a widebody
void carpartanim_set_styles(int hoodStyle, bool hood22, int doorStyle);

// Starts a location opening or closing. Ignored when it is already there or going that
// way; reversing mid-swing keeps the position. The caller plays the sound.
void carpartanim_trigger(int loc, bool open);
// The same at a playback speed; carpartanim_trigger() is 1. A magazine cover uses 20 to
// pose the car within a few frames.
void carpartanim_trigger_speed(int loc, bool open, float speed);
int carpartanim_state(int loc);
// Length of a location's current swing at speed 1, in seconds.
float carpartanim_length(int loc);
// Snaps the doors and any hood but the regular one shut (KillDoorAndSplitHoodAnimations,
// 0x80051e14).
void carpartanim_kill_doors_and_split_hood(void);
// Every part shut at once (a new car, leaving the shop).
void carpartanim_reset(void);

// Fills in the pose for the next car draw and moves finished swings on to open or closed.
// `fe` marks a frontend draw.
void carpartanim_pose(Model3DPartPose* p, bool fe);
