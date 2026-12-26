#ifndef CHEATS_H
#define CHEATS_H

// The PC's cheat codes, entered with 3DS buttons on the title screen.
//
// Entering a code marks its record active, and the rest of the game asks through the
// lookups below whether a given cheat is on. Entry only works while the title screen
// is up. Retail's manager is SPEED2.EXE object 0x865930 (built by 0x575770, matcher
// 0x57B8B0), with twenty records at 0x7FB960.
//
// PORT: with no keyboard, the codes are the GameCube version's 8-press button
// sequences (EasterEggs table, Speed.elf 0x801A3C54), with L1 -> L, R1 -> R,
// Square -> Y and the D-Pad as is. CHEAT_CODES.MD has the table.

#include <3ds.h>
#include <stdbool.h>

#define CHEAT_CAT_VISUAL  1   // car parts of a level (QuickRaceUnlocker)
#define CHEAT_CAT_PERF    2   // performance packages of a level
#define CHEAT_CAT_SPECIAL 5   // 2 = $200, 3 = RX-8/Skyline + contest vinyls, 4 = $1000
#define CHEAT_CAT_SPONSOR 6   // a sponsor car, by its preset name hash
#define CHEAT_CAT_VINYL   7   // a manufacturer vinyl, by its part name hash

#define CHEAT_COUNT 20

// Resets the table with every cheat off. `region` is the build region (cardb.h): the
// Best Buy vinyl's code only works in region 0, and in the port's Region=all.
void cheats_init(int region);

// Turns code entry on (the title screen is up) or off (0x579C90/0x579CA0).
void cheats_set_entry(bool on);

// What one frame's input did.
typedef struct {
	int  record;      // the record activated, -1 for none
	bool wasActive;   // it already was, so no sound is played (0x579CB0)
	unsigned deposit; // cash to add to the wallet right now, usually 0
} CheatFeed;

// Feeds one frame of input while entry is on. Every button pressed this frame goes
// into the 8-press window, except START and A, which leave the screen.
// `careerStarted` and `cash` decide whether a cash cheat pays out at once.
CheatFeed cheats_feed(u32 kDown, bool careerStarted, unsigned cash);

// Is this cheat on? With several matching records only the first counts, as in retail
// (0x576000).
bool cheats_lookup(int category, u32 param);

// The same question per kind of cheat, with the retail wrapper's address.
bool cheats_visual_level(int level);           // 0x579D80
bool cheats_perf_level(int level);             // 0x579D90
bool cheats_sponsor_car(u32 presetHash);       // 0x579D70
bool cheats_manufacturer_vinyl(u32 partHash);  // 0x579DA0
bool cheats_contest_vinyls(void);              // 0x579D60
bool cheats_stock_car_type(int carType);       // 0x579D30: RX-8 0x15, Skyline 0x1B

// The bonus cash a new career starts with, from the cash cheats (0x576090).
unsigned cheats_start_cash(void);

// Record `i`'s PC code, for log lines.
const char* cheats_pc_code(int i);

#endif
